#include "omni/InputSounds.h"

#include <algorithm>
#include <cmath>

namespace tools3000::omni {
constexpr DWORD kRate = 32000;

// A short noisy attack followed by two damped resonances. No sound files needed.
InputSounds::Samples InputSounds::makeClick(bool keyboard) {
    Samples samples{};
    unsigned noise = 1;
    for (size_t i = 0; i < samples.size(); ++i) {
        noise = noise * 1664525u + 1013904223u;
        const double t = static_cast<double>(i) / kRate;
        const double phase = 6.28318530718 * t * (keyboard ? 540 : 1870);
        const double attack = (noise / 2147483648.0 - 1) * std::exp(-900 * t);
        const double body = (std::sin(phase) + 0.5 * std::sin(2.7 * phase)) *
                            std::exp(-(keyboard ? 210 : 420) * t);
        samples[i] = static_cast<short>(11000 * (body + attack));
    }
    return samples;
}

void InputSounds::configure(int keyboard, int mouse) {
    keyboard_ = std::clamp(keyboard, 0, 100);
    mouse_ = std::clamp(mouse, 0, 100);
    if (!keyboard_ && !mouse_) close();
}

void InputSounds::close() {
    if (!device_) return;
    waveOutReset(device_);
    for (auto& buffer : buffers_) {
        if (!(buffer.header.dwFlags & WHDR_PREPARED)) continue;
        waveOutUnprepareHeader(device_, &buffer.header, sizeof(WAVEHDR));
        buffer.header = {};
    }
    waveOutClose(device_);
    device_ = nullptr;
}

void InputSounds::play(bool keyboard) {
    const int volume = keyboard ? keyboard_ : mouse_;
    if (!volume) return;
    if (!device_) {
        WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, kRate, kRate * 2, 2, 16, 0};
        if (waveOutOpen(&device_, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            device_ = nullptr;
            return;
        }
    }
    static const auto key = makeClick(true);
    static const auto click = makeClick(false);
    const auto& samples = keyboard ? key : click;
    for (auto& buffer : buffers_) {
        auto& header = buffer.header;
        if (header.dwFlags & WHDR_INQUEUE) continue;
        if (!(header.dwFlags & WHDR_PREPARED)) {
            header.lpData = reinterpret_cast<LPSTR>(buffer.samples.data());
            header.dwBufferLength = sizeof(buffer.samples);
            if (waveOutPrepareHeader(device_, &header, sizeof(header)) != MMSYSERR_NOERROR) {
                close();
                return;
            }
        }
        for (size_t i = 0; i < samples.size(); ++i) {
            buffer.samples[i] = static_cast<short>(samples[i] * volume / 100);
        }
        if (waveOutWrite(device_, &header, sizeof(header)) != MMSYSERR_NOERROR) {
            // The default endpoint may have disappeared. Reopen on the next event.
            close();
        }
        return;
    }
    // All buffers are busy; drop the event instead of blocking the UI.
}

} // namespace tools3000::omni
