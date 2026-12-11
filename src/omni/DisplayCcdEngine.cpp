#include "DisplayCcdEngine.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

namespace omnitool::system_auto {

namespace {

template <typename T>
void writePod(std::ofstream& f, const T& v) {
    f.write(reinterpret_cast<const char*>(&v), sizeof(T));
}

template <typename T>
bool readPod(std::ifstream& f, T& v) {
    f.read(reinterpret_cast<char*>(&v), sizeof(T));
    return f.good();
}

} // namespace

bool DisplayCcdEngine::queryImpl(uint32_t flags, DisplaySnapshot& out, std::string& detail) {
    out.paths.clear();
    out.modes.clear();
    UINT32 numPaths = 0, numModes = 0;
    LONG rc = GetDisplayConfigBufferSizes(flags, &numPaths, &numModes);
    if (rc != ERROR_SUCCESS) {
        detail = "GetDisplayConfigBufferSizes 失败 rc=" + std::to_string(rc);
        return false;
    }
    out.paths.resize(numPaths);
    out.modes.resize(numModes);
    rc = QueryDisplayConfig(
        flags,
        &numPaths,
        out.paths.data(),
        &numModes,
        out.modes.data(),
        nullptr);
    if (rc != ERROR_SUCCESS) {
        detail = "QueryDisplayConfig 失败 rc=" + std::to_string(rc);
        return false;
    }
    out.paths.resize(numPaths);
    out.modes.resize(numModes);
    detail = "paths=" + std::to_string(numPaths) + ", modes=" + std::to_string(numModes);
    return true;
}

bool DisplayCcdEngine::queryCurrent(DisplaySnapshot& out, std::string& detail) {
    return queryImpl(QDC_ONLY_ACTIVE_PATHS, out, detail);
}

bool DisplayCcdEngine::queryAllPaths(DisplaySnapshot& out, std::string& detail) {
    return queryImpl(QDC_ALL_PATHS, out, detail);
}

bool DisplayCcdEngine::saveSnapshot(const std::wstring& filePath, std::string& error) {
    DisplaySnapshot snap;
    std::string detail;
    if (!queryCurrent(snap, detail)) {
        error = "读取当前显示配置失败: " + detail;
        return false;
    }
    try {
        std::filesystem::path p(filePath);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path());
        }
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        if (!f) {
            error = "无法创建快照文件";
            return false;
        }
        int32_t pathCount = static_cast<int32_t>(snap.paths.size());
        writePod(f, pathCount);
        for (const auto& path : snap.paths) {
            writePod(f, static_cast<uint32_t>(path.sourceInfo.adapterId.LowPart));
            writePod(f, static_cast<int32_t>(path.sourceInfo.adapterId.HighPart));
            writePod(f, static_cast<uint32_t>(path.sourceInfo.id));
            writePod(f, static_cast<uint32_t>(path.sourceInfo.modeInfoIdx));
            writePod(f, static_cast<uint32_t>(path.sourceInfo.statusFlags));

            writePod(f, static_cast<uint32_t>(path.targetInfo.adapterId.LowPart));
            writePod(f, static_cast<int32_t>(path.targetInfo.adapterId.HighPart));
            writePod(f, static_cast<uint32_t>(path.targetInfo.id));
            writePod(f, static_cast<uint32_t>(path.targetInfo.modeInfoIdx));
            writePod(f, static_cast<uint32_t>(path.targetInfo.outputTechnology));
            writePod(f, static_cast<uint32_t>(path.targetInfo.rotation));
            writePod(f, static_cast<uint32_t>(path.targetInfo.scaling));
            writePod(f, static_cast<uint32_t>(path.targetInfo.refreshRate.Numerator));
            writePod(f, static_cast<uint32_t>(path.targetInfo.refreshRate.Denominator));
            writePod(f, static_cast<uint32_t>(path.targetInfo.scanLineOrdering));
            writePod(f, static_cast<int32_t>(path.targetInfo.targetAvailable));
            writePod(f, static_cast<uint32_t>(path.targetInfo.statusFlags));

            writePod(f, static_cast<uint32_t>(path.flags));
        }

        int32_t modeCount = static_cast<int32_t>(snap.modes.size());
        writePod(f, modeCount);
        for (const auto& m : snap.modes) {
            writePod(f, static_cast<uint32_t>(m.infoType));
            writePod(f, static_cast<uint32_t>(m.id));
            writePod(f, static_cast<uint32_t>(m.adapterId.LowPart));
            writePod(f, static_cast<int32_t>(m.adapterId.HighPart));
            // 48 字节 modeInfo union，与旧版 C# .dsc 格式逐字节一致
            uint8_t unionBytes[48] = {};
            std::memcpy(unionBytes, &m.targetMode, sizeof(unionBytes));
            f.write(reinterpret_cast<const char*>(unionBytes), sizeof(unionBytes));
        }
        return f.good();
    } catch (const std::exception& ex) {
        error = std::string("保存快照异常: ") + ex.what();
        return false;
    }
}

bool DisplayCcdEngine::loadSnapshot(const std::wstring& filePath, DisplaySnapshot& out, std::string& error) {
    out.paths.clear();
    out.modes.clear();
    std::ifstream f(std::filesystem::path(filePath), std::ios::binary);
    if (!f) {
        error = "快照文件不存在或无法打开";
        return false;
    }
    int32_t pathCount = 0;
    if (!readPod(f, pathCount) || pathCount < 0 || pathCount > 64) {
        error = "快照文件头损坏（pathCount 异常）";
        return false;
    }
    out.paths.resize(static_cast<size_t>(pathCount));
    for (int32_t i = 0; i < pathCount; ++i) {
        auto& p = out.paths[static_cast<size_t>(i)];
        std::memset(&p, 0, sizeof(p));
        uint32_t u32 = 0;
        int32_t i32 = 0;
        if (!readPod(f, u32)) return false; p.sourceInfo.adapterId.LowPart = u32;
        if (!readPod(f, i32)) return false; p.sourceInfo.adapterId.HighPart = i32;
        if (!readPod(f, u32)) return false; p.sourceInfo.id = u32;
        if (!readPod(f, u32)) return false; p.sourceInfo.modeInfoIdx = u32;
        if (!readPod(f, u32)) return false; p.sourceInfo.statusFlags = u32;

        if (!readPod(f, u32)) return false; p.targetInfo.adapterId.LowPart = u32;
        if (!readPod(f, i32)) return false; p.targetInfo.adapterId.HighPart = i32;
        if (!readPod(f, u32)) return false; p.targetInfo.id = u32;
        if (!readPod(f, u32)) return false; p.targetInfo.modeInfoIdx = u32;
        if (!readPod(f, u32)) return false; p.targetInfo.outputTechnology = static_cast<DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY>(u32);
        if (!readPod(f, u32)) return false; p.targetInfo.rotation = static_cast<DISPLAYCONFIG_ROTATION>(u32);
        if (!readPod(f, u32)) return false; p.targetInfo.scaling = static_cast<DISPLAYCONFIG_SCALING>(u32);
        if (!readPod(f, u32)) return false; p.targetInfo.refreshRate.Numerator = u32;
        if (!readPod(f, u32)) return false; p.targetInfo.refreshRate.Denominator = u32;
        if (!readPod(f, u32)) return false; p.targetInfo.scanLineOrdering = static_cast<DISPLAYCONFIG_SCANLINE_ORDERING>(u32);
        if (!readPod(f, i32)) return false; p.targetInfo.targetAvailable = i32;
        if (!readPod(f, u32)) return false; p.targetInfo.statusFlags = u32;

        if (!readPod(f, u32)) return false; p.flags = u32;
    }

    int32_t modeCount = 0;
    if (!readPod(f, modeCount) || modeCount < 0 || modeCount > 128) {
        error = "快照文件损坏（modeCount 异常）";
        return false;
    }
    out.modes.resize(static_cast<size_t>(modeCount));
    for (int32_t i = 0; i < modeCount; ++i) {
        auto& m = out.modes[static_cast<size_t>(i)];
        std::memset(&m, 0, sizeof(m));
        uint32_t u32 = 0;
        int32_t i32 = 0;
        if (!readPod(f, u32)) return false; m.infoType = static_cast<DISPLAYCONFIG_MODE_INFO_TYPE>(u32);
        if (!readPod(f, u32)) return false; m.id = u32;
        if (!readPod(f, u32)) return false; m.adapterId.LowPart = u32;
        if (!readPod(f, i32)) return false; m.adapterId.HighPart = i32;
        uint8_t unionBytes[48] = {};
        f.read(reinterpret_cast<char*>(unionBytes), sizeof(unionBytes));
        if (!f.good()) return false;
        std::memcpy(&m.targetMode, unionBytes, sizeof(unionBytes));
    }
    return true;
}

DisplaySnapshot DisplayCcdEngine::remapToCurrent(
    const DisplaySnapshot& saved,
    const DisplaySnapshot& allCurrent,
    std::vector<uint32_t>& missingTargets) {
    missingTargets.clear();
    std::unordered_map<uint32_t, LUID> targetMap;
    std::unordered_map<uint32_t, LUID> sourceMap;
    std::map<std::pair<uint32_t, int32_t>, int> adapterFreq;

    for (const auto& p : allCurrent.paths) {
        targetMap[p.targetInfo.id] = p.targetInfo.adapterId;
        sourceMap[p.sourceInfo.id] = p.sourceInfo.adapterId;
        if (p.targetInfo.adapterId.LowPart != 0 || p.targetInfo.adapterId.HighPart != 0) {
            adapterFreq[{p.targetInfo.adapterId.LowPart, p.targetInfo.adapterId.HighPart}]++;
        }
    }

    bool hasSole = (adapterFreq.size() == 1);
    LUID sole = {};
    if (hasSole) {
        sole.LowPart = adapterFreq.begin()->first.first;
        sole.HighPart = adapterFreq.begin()->first.second;
    }

    DisplaySnapshot remapped = saved;
    for (auto& p : remapped.paths) {
        auto itT = targetMap.find(p.targetInfo.id);
        if (itT != targetMap.end()) {
            p.targetInfo.adapterId = itT->second;
            auto itS = sourceMap.find(p.sourceInfo.id);
            p.sourceInfo.adapterId = (itS != sourceMap.end()) ? itS->second : itT->second;
        } else if (hasSole) {
            p.targetInfo.adapterId = sole;
            p.sourceInfo.adapterId = sole;
        } else {
            missingTargets.push_back(p.targetInfo.id);
        }
    }

    for (auto& m : remapped.modes) {
        if (m.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
            auto it = targetMap.find(m.id);
            if (it != targetMap.end()) m.adapterId = it->second;
            else if (hasSole) m.adapterId = sole;
        } else if (m.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
            auto it = sourceMap.find(m.id);
            if (it != sourceMap.end()) m.adapterId = it->second;
            else if (hasSole) m.adapterId = sole;
        } else if (hasSole) {
            m.adapterId = sole;
        }
    }
    return remapped;
}

bool DisplayCcdEngine::applyWithFallback(const DisplaySnapshot& snap, std::string& error) {
    if (snap.paths.empty()) {
        error = "快照为空，没有任何显示器路径";
        return false;
    }
    // 三档逐级放宽（继承 MyTool 实机防坑经验）
    const uint32_t attempts[] = {
        SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE,
        SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_SAVE_TO_DATABASE,
        SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES,
    };
    std::ostringstream codes;
    for (size_t i = 0; i < std::size(attempts); ++i) {
        auto pathsCopy = snap.paths;
        auto modesCopy = snap.modes;
        LONG rc = SetDisplayConfig(
            static_cast<UINT32>(pathsCopy.size()),
            pathsCopy.data(),
            static_cast<UINT32>(modesCopy.size()),
            modesCopy.data(),
            attempts[i]);
        if (rc == ERROR_SUCCESS) {
            return true;
        }
        if (i > 0) codes << " / ";
        codes << "0x" << std::hex << rc;
    }
    error = "SetDisplayConfig 全部重试失败: " + codes.str();
    return false;
}

bool DisplayCcdEngine::applySnapshot(const std::wstring& filePath, std::string& error) {
    DisplaySnapshot saved;
    if (!loadSnapshot(filePath, saved, error)) {
        return false;
    }
    DisplaySnapshot allCurrent;
    std::string detail;
    if (!queryAllPaths(allCurrent, detail)) {
        error = "查询当前显示拓扑失败: " + detail;
        return false;
    }
    std::vector<uint32_t> missing;
    DisplaySnapshot remapped = remapToCurrent(saved, allCurrent, missing);
    if (!missing.empty()) {
        std::ostringstream oss;
        oss << "找不到快照所需的显示器输出口 targetId: ";
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << missing[i];
        }
        oss << "，请重新保存快照";
        error = oss.str();
        return false;
    }
    return applyWithFallback(remapped, error);
}

bool DisplayCcdEngine::matchesCurrent(const std::wstring& filePath) {
    DisplaySnapshot saved, current;
    std::string err;
    if (!loadSnapshot(filePath, saved, err) || !queryCurrent(current, err)) {
        return false;
    }
    std::set<uint32_t> savedTargets, curTargets;
    for (const auto& p : saved.paths) savedTargets.insert(p.targetInfo.id);
    for (const auto& p : current.paths) curTargets.insert(p.targetInfo.id);
    return !savedTargets.empty() && savedTargets == curTargets;
}

std::string DisplayCcdEngine::describeCurrentLayout() {
    struct MonDesc {
        bool primary;
        int w, h, x, y;
    };
    std::vector<MonDesc> mons;
    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
            auto* vec = reinterpret_cast<std::vector<MonDesc>*>(lParam);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMon, &mi)) {
                vec->push_back({
                    (mi.dwFlags & MONITORINFOF_PRIMARY) != 0,
                    mi.rcMonitor.right - mi.rcMonitor.left,
                    mi.rcMonitor.bottom - mi.rcMonitor.top,
                    mi.rcMonitor.left,
                    mi.rcMonitor.top
                });
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&mons));
    std::ostringstream oss;
    oss << "当前 " << mons.size() << " 块屏：";
    for (size_t i = 0; i < mons.size(); ++i) {
        if (i > 0) oss << " | ";
        oss << (mons[i].primary ? "主屏 " : "副屏 ")
            << mons[i].w << "x" << mons[i].h << "@(" << mons[i].x << "," << mons[i].y << ")";
    }
    return oss.str();
}

} // namespace omnitool::system_auto
