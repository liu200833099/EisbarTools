#pragma once

#include "DisplayCcdEngine.h"
#include "DisplayAttempts.h"
#include "WifiFailoverEngine.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace omnitool::system_auto {

/// 定时切屏调度器 + 有线断网回退 WiFi 监控状态机
/// - 每 5 秒检查定时切屏规则（8 小时补触发窗口覆盖睡眠/锁屏，同一天成功后不重复，失败最多重试两次，支持星期勾选）；
/// - 按 poll_seconds 异步轮询有线网卡与外网连通性（物理断网立即触发，无外网连续失败防抖，冷却期防重复弹窗）。
class SystemAutoScheduler {
public:
    using DisplayTriggerCb = std::function<void(const DisplayRule& rule)>;
    using NetworkTriggerCb = std::function<void(const NetworkFailoverConfig& cfg, const std::string& reason)>;

    SystemAutoScheduler();
    ~SystemAutoScheduler();

    void configure(
        std::vector<DisplayRule> rules,
        NetworkFailoverConfig netCfg,
        DisplayTriggerCb onDisplayTrigger,
        NetworkTriggerCb onNetworkTrigger);

    void start();
    void stop();
    void displayFailed(const DisplayRule& rule);

    /// 单步时间评估（暴露为公开纯逻辑，方便单元测试直接验证 8 小时补触发与星期掩码）
    static bool shouldRuleFire(
        const DisplayRule& rule,
        int year, int month, int day, int weekday0Sun, int hour, int minute,
        const std::string& lastFiredDateKey,
        std::string& outDateKey);

private:
    void workerLoop();
    void checkDisplayRules();
    void checkNetwork();

    mutable std::mutex mu_;
    std::vector<DisplayRule> rules_;
    NetworkFailoverConfig net_cfg_;
    DisplayTriggerCb on_display_;
    NetworkTriggerCb on_network_;

    std::unordered_map<std::string, DisplayAttempts> display_attempts_;
    int no_internet_fails_ = 0;
    std::chrono::steady_clock::time_point net_cooldown_until_{};
    std::chrono::steady_clock::time_point next_net_poll_{};

    std::atomic<bool> running_{false};
    std::thread worker_;
};

} // namespace omnitool::system_auto
