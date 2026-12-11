#pragma once

#include <string>

namespace omnitool::system_auto {

/// 有线网络监控与 WiFi 回退配置
struct NetworkFailoverConfig {
    bool enabled = true;
    std::string target_ssid = "SHJY";
    int poll_seconds = 60;
    bool watch_no_internet = true;
    int no_internet_fail_threshold = 3;
    std::string ping_host = "223.5.5.5";
    bool revert_when_wired_back = false;
    int cooldown_minutes = 5;
};

/// 原生 Win32 网络探测与 WlanApi WiFi 连接引擎（无 netsh 子进程阻塞与 GBK 编码坑）
class WifiFailoverEngine {
public:
    /// 有线物理网卡（已排除虚拟网卡）当前是否处于 Up 状态
    static bool isWiredConnected();

    /// 无线网卡是否启用
    static bool isWifiAdapterUp();

    /// 查询当前连接的 WiFi SSID（未连接返回空串）
    static std::string getConnectedWifiSsid();

    /// ICMP Ping 探测外网（IcmpSendEcho，支持 IPv4 地址与域名）
    static bool pingHost(const std::string& host, uint32_t timeoutMs = 1500);

    /// 使用原生 WlanApi 连接本机已保存配置文件的指定 SSID
    static bool connectWifi(const std::string& ssid, std::string& outMessage);
};

} // namespace omnitool::system_auto
