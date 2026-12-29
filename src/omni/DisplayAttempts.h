#pragma once

#include <chrono>
#include <string>

namespace omnitool::system_auto {

// Reserve before posting the asynchronous dialog. Only an explicit failure
// reopens the reservation. A user cancellation ends this day's attempt.
class DisplayAttempts {
public:
    using Clock = std::chrono::steady_clock;
    bool begin(const std::string& date, Clock::time_point now) {
        if (date != date_) {
            date_ = date;
            attempts_ = 0;
        } else if (!retry_ || now < next_ || attempts_ >= 3) {
            return false;
        }
        retry_ = false;
        ++attempts_;
        return true;
    }

    void failed(Clock::time_point now) {
        retry_ = true;
        next_ = now + std::chrono::minutes(1);
    }

private:
    std::string date_;
    int attempts_ = 0;
    bool retry_ = false;
    Clock::time_point next_{};
};

} // namespace omnitool::system_auto
