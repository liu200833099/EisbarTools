#include "omni/InputFeedback.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/hotkey/MouseHook.h"
#include "core/ipc/MessageBridge.h"

#include <algorithm>

namespace tools3000::omni {
using core::ConfigManager;
using core::MainThreadDispatcher;
using core::MessageBridge;
using core::MouseHook;

InputFeedback& InputFeedback::instance() {
    static InputFeedback feedback;
    return feedback;
}

bool InputFeedback::isEnabled(std::string_view id) {
    return ConfigManager::instance().get<bool>("/plugins/" + std::string(id) + "/enabled", false);
}

nlohmann::json InputFeedback::state() {
    auto& cfg = ConfigManager::instance();
    return {
        {"desktop_pet", isEnabled("desktop_pet")},
        {"mouse_sound", isEnabled("mouse_sound")},
        {"keyboard_sound", isEnabled("keyboard_sound")},
        {"petScale", std::clamp(cfg.get<int>("/omni/feedback/petScale", 100), 50, 200)},
        {"mouseVolume", std::clamp(cfg.get<int>("/omni/feedback/mouseVolume", 50), 0, 100)},
        {"keyboardVolume", std::clamp(cfg.get<int>("/omni/feedback/keyboardVolume", 50), 0, 100)}
    };
}

void InputFeedback::initialize() {
    if (configListener_) return;
    configListener_ = ConfigManager::instance().onChange([](const std::string& key) {
        // Reset, import and the file watcher all publish "*". Read the current
        // config on the UI thread instead of applying possibly stale snapshots.
        if (key != "*" && key != "/omni/feedback" && key != "/plugins/desktop_pet/enabled" &&
            key != "/plugins/mouse_sound/enabled" && key != "/plugins/keyboard_sound/enabled") return;
        MainThreadDispatcher::instance().post([notify = key == "*"] {
            auto& feedback = instance();
            if (feedback.configListener_) feedback.reload(notify);
        });
    });
    reload(false);
}

void InputFeedback::shutdown() {
    if (!configListener_) return;
    ConfigManager::instance().removeOnChange(configListener_);
    configListener_ = 0;
    active_.store(0);
    MouseHook::instance().setFeedbackCallback(nullptr);
    pet_.hide();
    sounds_.configure(0, 0);
    settings_ = nullptr;
}

void InputFeedback::reload(bool notify) {
    auto next = state();
    if (next == settings_) return;
    settings_ = std::move(next);
    apply();
    if (notify) {
        // Individual module edits already send their own plugins:changed event.
        MessageBridge::instance().pushEvent("plugins:changed", {{"source", "feedbackReload"}});
        MessageBridge::instance().pushEvent("omni.feedback.changed", settings_);
    }
}

void InputFeedback::setSuspended(bool suspended) {
    if (suspended_ == suspended) return;
    suspended_ = suspended;
    if (configListener_) apply();
}

void InputFeedback::apply() {
    unsigned flags = 0;
    if (settings_.at("desktop_pet").get<bool>()) flags |= Pet;
    if (settings_.at("mouse_sound").get<bool>()) flags |= Mouse;
    if (settings_.at("keyboard_sound").get<bool>()) flags |= Keyboard;
    const unsigned active = suspended_ ? 0 : flags;
    active_.store(active);
    MouseHook::instance().setFeedbackCallback((active & (Pet | Mouse))
        ? +[](WPARAM message) noexcept { instance().onInputActivity(message); }
        : nullptr);
    if (!(flags & Pet)) pet_.hide();
    else if (suspended_) pet_.suspend();
    else pet_.show(settings_.at("petScale").get<int>());
    sounds_.configure((active & Keyboard) ? settings_.at("keyboardVolume").get<int>() : 0,
                      (active & Mouse) ? settings_.at("mouseVolume").get<int>() : 0);
}

void InputFeedback::onInputActivity(WPARAM wp) noexcept {
    const unsigned active = active_.load();
    if (!active) return;
    const bool move = wp == WM_MOUSEMOVE;
    const bool key = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    const bool click = wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN ||
                       wp == WM_MBUTTONDOWN || wp == WM_XBUTTONDOWN;
    if (!move && !key && !click) return;
    const unsigned targets = active & (Pet | (key ? Keyboard : click ? Mouse : 0u));
    if (!targets) return;
    if (move) {
        static thread_local ULONGLONG lastMove = 0;
        const auto now = GetTickCount64();
        if (now - lastMove < 40) return;
        lastMove = now;
    }
    MainThreadDispatcher::instance().postDeferred([this, targets, key, move] {
        // Foreground or settings can change after a low-level event is queued.
        const unsigned current = targets & active_.load();
        if (current & Pet) {
            if (move) pet_.onMouseMove();
            else if (key) pet_.onKey();
            else pet_.onMouseClick();
        }
        if (current & (Keyboard | Mouse)) sounds_.play(key);
    });
}

} // namespace tools3000::omni
