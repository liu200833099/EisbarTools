#include "WifiFailoverEngine.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <wlanapi.h>

#include <algorithm>
#include <cctype>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "wlanapi.lib")

namespace omnitool::system_auto {

namespace {

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string wideToUtf8(const wchar_t* w) {
    if (!w || !*w) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

bool isVirtualAdapter(const IP_ADAPTER_ADDRESSES* a) {
    std::string desc = toLowerAscii(wideToUtf8(a->Description) + " " + wideToUtf8(a->FriendlyName));
    static const char* kVirtualHints[] = {
        "virtual", "vmware", "vbox", "hyper-v", "wsl", "vethernet", "tap-", "tun",
        "wireguard", "tailscale", "zerotier", "loopback", "bluetooth", "sangfor",
        "clash", "mihomo", "wintun", "npcap", "nordlynx", "vpn"
    };
    for (const char* hint : kVirtualHints) {
        if (desc.find(hint) != std::string::npos) return true;
    }
    return false;
}

} // namespace

bool WifiFailoverEngine::isWiredConnected() {
    ULONG bufSize = 16 * 1024;
    std::vector<uint8_t> buf(bufSize);
    ULONG rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
                                    reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufSize);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufSize);
        rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
                                  reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufSize);
    }
    if (rc != NO_ERROR) return false;

    for (auto* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a; a = a->Next) {
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_GIGABITETHERNET) continue;
        if (isVirtualAdapter(a)) continue;
        if (a->OperStatus == IfOperStatusUp) return true;
    }
    return false;
}

bool WifiFailoverEngine::isWifiAdapterUp() {
    ULONG bufSize = 16 * 1024;
    std::vector<uint8_t> buf(bufSize);
    ULONG rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
                                    reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufSize);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufSize);
        rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
                                  reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufSize);
    }
    if (rc != NO_ERROR) return false;

    for (auto* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a; a = a->Next) {
        if (a->IfType == IF_TYPE_IEEE80211 && a->OperStatus == IfOperStatusUp) return true;
    }
    return false;
}

std::string WifiFailoverEngine::getConnectedWifiSsid() {
    DWORD negotiated = 0;
    HANDLE client = nullptr;
    if (WlanOpenHandle(2, nullptr, &negotiated, &client) != ERROR_SUCCESS) return {};

    std::string ssid;
    PWLAN_INTERFACE_INFO_LIST ifList = nullptr;
    if (WlanEnumInterfaces(client, nullptr, &ifList) == ERROR_SUCCESS && ifList) {
        for (DWORD i = 0; i < ifList->dwNumberOfItems; ++i) {
            const auto& info = ifList->InterfaceInfo[i];
            if (info.isState != wlan_interface_state_connected) continue;
            DWORD dataSize = 0;
            PWLAN_CONNECTION_ATTRIBUTES attrs = nullptr;
            WLAN_OPCODE_VALUE_TYPE opType = wlan_opcode_value_type_invalid;
            if (WlanQueryInterface(
                    client, &info.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr,
                    &dataSize, reinterpret_cast<PVOID*>(&attrs), &opType) == ERROR_SUCCESS &&
                attrs) {
                const auto& dot = attrs->wlanAssociationAttributes.dot11Ssid;
                if (dot.uSSIDLength > 0 && dot.uSSIDLength <= DOT11_SSID_MAX_LENGTH) {
                    ssid.assign(reinterpret_cast<const char*>(dot.ucSSID), dot.uSSIDLength);
                }
                WlanFreeMemory(attrs);
                if (!ssid.empty()) break;
            }
        }
        WlanFreeMemory(ifList);
    }
    WlanCloseHandle(client, nullptr);
    return ssid;
}

bool WifiFailoverEngine::pingHost(const std::string& host, uint32_t timeoutMs) {
    if (host.empty()) return false;
    IN_ADDR addr = {};
    if (InetPtonA(AF_INET, host.c_str(), &addr) != 1) {
        WSADATA wsa = {};
        bool wsaOk = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
        addrinfo hints = {};
        hints.ai_family = AF_INET;
        addrinfo* res = nullptr;
        bool resolved = false;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
            addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
            freeaddrinfo(res);
            resolved = true;
        }
        if (wsaOk) WSACleanup();
        if (!resolved) return false;
    }

    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) return false;

    char sendData[16] = "OmniToolPing";
    uint8_t replyBuf[sizeof(ICMP_ECHO_REPLY) + 64] = {};
    DWORD replies = IcmpSendEcho(icmp, addr.S_un.S_addr, sendData, sizeof(sendData), nullptr,
                                 replyBuf, sizeof(replyBuf), timeoutMs);
    bool ok = false;
    if (replies > 0) {
        const auto* rep = reinterpret_cast<const ICMP_ECHO_REPLY*>(replyBuf);
        ok = (rep->Status == IP_SUCCESS);
    }
    IcmpCloseHandle(icmp);
    return ok;
}

bool WifiFailoverEngine::connectWifi(const std::string& ssid, std::string& outMessage) {
    if (ssid.empty()) {
        outMessage = "目标 WiFi 名称为空";
        return false;
    }
    DWORD negotiated = 0;
    HANDLE client = nullptr;
    DWORD rc = WlanOpenHandle(2, nullptr, &negotiated, &client);
    if (rc != ERROR_SUCCESS) {
        outMessage = "无法打开 WLAN 服务（错误码 " + std::to_string(rc) + "）";
        return false;
    }

    bool connected = false;
    PWLAN_INTERFACE_INFO_LIST ifList = nullptr;
    if (WlanEnumInterfaces(client, nullptr, &ifList) == ERROR_SUCCESS && ifList) {
        std::wstring profileW = utf8ToWide(ssid);
        for (DWORD i = 0; i < ifList->dwNumberOfItems; ++i) {
            const auto& info = ifList->InterfaceInfo[i];
            WLAN_CONNECTION_PARAMETERS params = {};
            params.wlanConnectionMode = wlan_connection_mode_profile;
            params.strProfile = profileW.c_str();
            params.pDot11Ssid = nullptr;
            params.pDesiredBssidList = nullptr;
            params.dot11BssType = dot11_BSS_type_infrastructure;
            params.dwFlags = 0;
            rc = WlanConnect(client, &info.InterfaceGuid, &params, nullptr);
            if (rc == ERROR_SUCCESS) {
                connected = true;
                outMessage = "已通过 WlanApi 发起连接：" + ssid;
                break;
            }
        }
        if (!connected && ifList->dwNumberOfItems == 0) {
            outMessage = "未找到可用的无线网卡";
        } else if (!connected) {
            outMessage = "连接 WiFi「" + ssid + "」失败，请确认 Windows 已保存该网络配置文件（rc=" + std::to_string(rc) + "）";
        }
        WlanFreeMemory(ifList);
    } else {
        outMessage = "枚举无线网卡失败";
    }
    WlanCloseHandle(client, nullptr);
    return connected;
}

} // namespace omnitool::system_auto
