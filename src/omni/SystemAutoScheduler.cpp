#include "SystemAutoScheduler.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace omnitool::system_auto {

namespace {

std::string ruleKey(const DisplayRule& rule) {
    return (rule.snapshot_file.empty() ? rule.name : rule.snapshot_file) + "|" + rule.time_hhmm;
}

bool parseHhMm(const std::string& s, int& outHour, int& outMin) {
    int h = -1, m = -1;
    if (sscanf_s(s.c_str(), "%d:%d", &h, &m) != 2) return false;
    if (h < 0 || h > 23 || m < 0 || m > 59) return false;
    outHour = h;
    outMin = m;
    return true;
}

bool equalsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

SystemAutoScheduler::SystemAutoScheduler() = default;

SystemAutoScheduler::~SystemAutoScheduler() {
    stop();
}

void SystemAutoScheduler::configure(
    std::vector<DisplayRule> rules,
    NetworkFailoverConfig netCfg,
    DisplayTriggerCb onDisplayTrigger,
    NetworkTriggerCb onNetworkTrigger) {
    std::lock_guard<std::mutex> lk(mu_);
    rules_ = std::move(rules);
    net_cfg_ = std::move(netCfg);
    on_display_ = std::move(onDisplayTrigger);
    on_network_ = std::move(onNetworkTrigger);
    no_internet_fails_ = 0;
    next_net_poll_ = std::chrono::steady_clock::now();
}

void SystemAutoScheduler::start() {
    if (running_.exchange(true)) return;
    worker_ = std::thread(&SystemAutoScheduler::workerLoop, this);
}

void SystemAutoScheduler::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) worker_.join();
}

bool SystemAutoScheduler::shouldRuleFire(
    const DisplayRule& rule,
    int year, int month, int day, int weekday0Sun, int hour, int minute,
    const std::string& lastFiredDateKey,
    std::string& outDateKey) {
    if (!rule.enabled || rule.time_hhmm.empty()) return false;
    if (weekday0Sun < 0 || weekday0Sun > 6) return false;
    if ((rule.weekday_mask & (1u << weekday0Sun)) == 0) return false;

    int targetH = 0, targetM = 0;
    if (!parseHhMm(rule.time_hhmm, targetH, targetM)) return false;

    int nowTotalMin = hour * 60 + minute;
    int targetTotalMin = targetH * 60 + targetM;
    int deltaMin = nowTotalMin - targetTotalMin;

    // 8 小时补触发窗口（480 分钟），覆盖睡眠/锁屏/临时关机
    if (deltaMin < 0 || deltaMin > 8 * 60) return false;

    char dateBuf[32] = {};
    std::snprintf(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d", year, month, day);
    outDateKey = dateBuf;
    return lastFiredDateKey != outDateKey;
}

void SystemAutoScheduler::displayFailed(const DisplayRule& rule) {
    std::lock_guard<std::mutex> lk(mu_);
    display_attempts_[ruleKey(rule)].failed(DisplayAttempts::Clock::now());
}

void SystemAutoScheduler::checkDisplayRules() {
    std::time_t tt = std::time(nullptr);
    std::tm lt = {};
    localtime_s(&lt, &tt);

    std::vector<DisplayRule> toFire;
    DisplayTriggerCb cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cb = on_display_;
        const auto now = DisplayAttempts::Clock::now();
        for (const auto& rule : rules_) {
            std::string todayKey;
            if (shouldRuleFire(rule, lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                               lt.tm_wday, lt.tm_hour, lt.tm_min, "", todayKey) &&
                display_attempts_[ruleKey(rule)].begin(todayKey, now)) {
                toFire.push_back(rule);
            }
        }
    }
    if (cb) {
        for (const auto& r : toFire) cb(r);
    }
}

void SystemAutoScheduler::checkNetwork() {
    NetworkFailoverConfig cfg;
    NetworkTriggerCb cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cfg = net_cfg_;
        cb = on_network_;
    }
    if (!cfg.enabled || !cb) return;

    auto now = std::chrono::steady_clock::now();
    if (now < net_cooldown_until_) return;

    std::string curSsid = WifiFailoverEngine::isWifiAdapterUp()
                              ? WifiFailoverEngine::getConnectedWifiSsid()
                              : std::string();
    if (!curSsid.empty() && equalsIgnoreCase(curSsid, cfg.target_ssid)) {
        no_internet_fails_ = 0;
        return;
    }

    if (!WifiFailoverEngine::isWiredConnected()) {
        if (!curSsid.empty()) {
            // 用户自己连了别的可用 WiFi，不去抢连
            net_cooldown_until_ = now + std::chrono::minutes((std::max)(1, cfg.cooldown_minutes));
            return;
        }
        net_cooldown_until_ = now + std::chrono::minutes((std::max)(1, cfg.cooldown_minutes));
        cb(cfg, "有线网络已断开");
        return;
    }

    if (cfg.watch_no_internet) {
        if (WifiFailoverEngine::pingHost(cfg.ping_host, 1500)) {
            no_internet_fails_ = 0;
            return;
        }
        no_internet_fails_++;
        if (no_internet_fails_ >= (std::max)(1, cfg.no_internet_fail_threshold)) {
            no_internet_fails_ = 0;
            net_cooldown_until_ = now + std::chrono::minutes((std::max)(1, cfg.cooldown_minutes));
            cb(cfg, "有线网络无法访问外网");
        }
    }
}

void SystemAutoScheduler::workerLoop() {
    int secCounter = 0;
    while (running_.load()) {
        // 每 5 秒扫一次定时切屏规则
        if (secCounter % 5 == 0) {
            checkDisplayRules();
        }
        auto now = std::chrono::steady_clock::now();
        if (now >= next_net_poll_) {
            int pollSec = 60;
            {
                std::lock_guard<std::mutex> lk(mu_);
                pollSec = (std::max)(10, net_cfg_.poll_seconds);
            }
            next_net_poll_ = now + std::chrono::seconds(pollSec);
            checkNetwork();
        }
        for (int i = 0; i < 10 && running_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        secCounter++;
    }
}

} // namespace omnitool::system_auto
