#pragma once

#include <windows.h>
#include <mmsystem.h>
#include <array>

namespace tools3000::omni {

// Fixed buffers stay alive until the driver returns them. UI thread only.
class InputSounds {
public:
    InputSounds() = default;
    InputSounds(const InputSounds&) = delete;
    InputSounds& operator=(const InputSounds&) = delete;
    ~InputSounds() { close(); }

    void configure(int keyboard, int mouse);
    void play(bool keyboard);

private:
    void close();
    using Samples = std::array<short, 960>;
    static Samples makeClick(bool keyboard);
    struct Buffer {
        WAVEHDR header{};
        Samples samples{};
    };
    Buffer buffers_[4]{};
    HWAVEOUT device_ = nullptr;
    int keyboard_ = 0;
    int mouse_ = 0;
};

} // namespace tools3000::omni
