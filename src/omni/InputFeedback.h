#pragma once

#include "omni/DesktopPet.h"
#include "omni/InputSounds.h"

#include <atomic>
#include <nlohmann/json.hpp>
#include <string_view>

namespace tools3000::omni {

// The settings describe user choices. Only the effective flags are visible to
// the hook threads, so temporarily muting overlays never changes those choices.
class InputFeedback {
public:
    static InputFeedback& instance();

    // UI thread. Foreground tracking starts before the Omni host initializes.
    void initialize();
    void shutdown();
    void setSuspended(bool suspended);

    static bool isEnabled(std::string_view moduleId);
    static nlohmann::json state();
    void onInputActivity(WPARAM message) noexcept;

private:
    InputFeedback() = default;
    void apply();
    void reload(bool notify);

    enum : unsigned { Pet = 1, Mouse = 2, Keyboard = 4 };
    std::atomic<unsigned> active_{0};
    bool suspended_ = false;
    size_t configListener_ = 0;
    nlohmann::json settings_;
    DesktopPet pet_;
    InputSounds sounds_;
};

} // namespace tools3000::omni
