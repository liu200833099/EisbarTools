#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace omnitool::system_auto {

/// 显示器 CCD 布局快照（字节级兼容旧版 MyTool .dsc 二进制格式）
struct DisplaySnapshot {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};

/// 定时切屏规则
struct DisplayRule {
    std::string name;
    std::string time_hhmm;        // "18:00"
    std::string snapshot_file;    // 相对 snapshots 目录
    bool enabled = true;
    uint8_t weekday_mask = 0x7F;  // bit0=周日 .. bit6=周六，默认全选七天
};

/// CCD API 显示器布局引擎（零外部依赖，支持重启后 LUID 自动重映射）
class DisplayCcdEngine {
public:
    static bool queryCurrent(DisplaySnapshot& out, std::string& detail);
    static bool queryAllPaths(DisplaySnapshot& out, std::string& detail);

    static bool saveSnapshot(const std::wstring& filePath, std::string& error);
    static bool loadSnapshot(const std::wstring& filePath, DisplaySnapshot& out, std::string& error);
    static bool applySnapshot(const std::wstring& filePath, std::string& error);

    /// 对比输出口及其主副屏位置、分辨率、方向、缩放和刷新率
    static bool matchesCurrent(const std::wstring& filePath);

    static bool sameLayout(const DisplaySnapshot& expected, const DisplaySnapshot& current);

    /// 返回给 UI 展示的一句话当前屏幕布局描述
    static std::string describeCurrentLayout();

    /// 按 targetId 重映射 adapterId LUID（重启后显卡 LUID 变化但物理输出口 targetId 稳定）
    static DisplaySnapshot remapToCurrent(
        const DisplaySnapshot& saved,
        const DisplaySnapshot& allCurrent,
        std::vector<uint32_t>& missingTargets);

private:
    static bool queryImpl(uint32_t flags, DisplaySnapshot& out, std::string& detail);
    static bool applyWithFallback(const DisplaySnapshot& snap, std::string& error);
};

} // namespace omnitool::system_auto
