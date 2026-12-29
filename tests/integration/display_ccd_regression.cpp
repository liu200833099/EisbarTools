// Standalone Windows CCD regression. Never call SDC_APPLY from this test.
#include "SystemAutoScheduler.h"
#include <cassert>
#include <iostream>

using namespace omnitool::system_auto;
using Engine = DisplayCcdEngine;

DISPLAYCONFIG_PATH_INFO route(DWORD adapter, UINT32 source, UINT32 target) {
    DISPLAYCONFIG_PATH_INFO path{};
    path.flags = DISPLAYCONFIG_PATH_ACTIVE;
    path.sourceInfo.adapterId.LowPart = path.targetInfo.adapterId.LowPart = adapter;
    path.sourceInfo.id = source;
    path.targetInfo.id = target;
    path.sourceInfo.modeInfoIdx = 0;
    path.targetInfo.modeInfoIdx = 1;
    path.targetInfo.targetAvailable = TRUE;
    return path;
}

void mapping() {
    DisplaySnapshot saved{{route(42, 0, 4354)}, {}};
    saved.modes.resize(2);
    saved.modes[0].infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    saved.modes[1].infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
    saved.modes[1].id = 4354;
    for (auto& m : saved.modes) m.adapterId.LowPart = 42;
    DisplaySnapshot live{{route(7, 0, 4354), route(8, 0, 256)}, {}};
    std::vector<uint32_t> missing;
    const auto fixed = Engine::remapToCurrent(saved, live, missing);
    assert(missing.empty());
    assert(fixed.paths[0].sourceInfo.adapterId.LowPart == 7);
    assert(fixed.paths[0].targetInfo.adapterId.LowPart == 7);
    for (auto& m : fixed.modes) assert(m.adapterId.LowPart == 7);
    assert(Engine::sameLayout(fixed, fixed));
    auto moved = fixed;
    moved.modes[0].sourceMode.position.x = -1920;
    assert(!Engine::sameLayout(fixed, moved));
    moved = fixed;
    moved.modes[0].sourceMode.width = 1280;
    assert(!Engine::sameLayout(fixed, moved));
    live.paths.push_back(route(9, 0, 4354));
    Engine::remapToCurrent(saved, live, missing);
    assert(missing.size() == 1);
    live.paths.push_back(route(42, 0, 4354));
    const auto exact = Engine::remapToCurrent(saved, live, missing);
    assert(missing.empty() && exact.modes[0].adapterId.LowPart == 42);
    live.paths.resize(1);
    live.paths[0].targetInfo.targetAvailable = FALSE;
    Engine::remapToCurrent(saved, live, missing);
    assert(missing.size() == 1);
    live.paths[0].targetInfo.targetAvailable = TRUE;
    saved.paths[0].sourceInfo.modeInfoIdx = 99;
    Engine::remapToCurrent(saved, live, missing);
    assert(missing.size() == 1);
}

void scheduling() {
    using namespace std::chrono_literals;
    DisplayAttempts state;
    auto t = DisplayAttempts::Clock::now();
    assert(state.begin("day1", t));
    assert(!state.begin("day1", t+2h));
    assert(state.begin("day2", t));
    state.failed(t);
    assert(!state.begin("day2", t+59s));
    assert(state.begin("day2", t+60s));
    state.failed(t+60s);
    assert(state.begin("day2", t+120s));
    state.failed(t+120s);
    assert(!state.begin("day2", t+180s));
    DisplayRule rule{"night", "18:00", "night.dsc", true, 2};
    std::string date;
    auto due = [&](int day, int hour) {
        return SystemAutoScheduler::shouldRuleFire(rule, 2026, 12, 28, day, hour, 0, "", date);
    };
    assert(!due(1, 17) && due(1, 18) && due(1, 21) && !due(2, 18));
}

int wmain(int argc, wchar_t** argv) {
    mapping();
    scheduling();
    std::cout << "CCD mapping, layout comparison and retry tests passed\n";
    for (int i = 1; i < argc; ++i) {
        DisplaySnapshot saved, all;
        std::string err;
        std::vector<uint32_t> missing;
        if (!Engine::loadSnapshot(argv[i], saved, err) || !Engine::queryAllPaths(all, err)) return 1;
        auto s = Engine::remapToCurrent(saved, all, missing);
        if (!missing.empty()) return 2;
        const auto rc = SetDisplayConfig(static_cast<UINT32>(s.paths.size()), s.paths.data(),
            static_cast<UINT32>(s.modes.size()), s.modes.data(),
            SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES);
        std::cout << "paths=" << s.paths.size() << " SDC_VALIDATE=" << rc
                  << " matches=" << Engine::matchesCurrent(argv[i]) << "\n";
        if (rc != ERROR_SUCCESS) return 3;
    }
}
