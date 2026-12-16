#ifndef RTC_WAKE_HH
#define RTC_WAKE_HH

#include <ctime>  // std::time_t for wake timestamps
#include <string> // std::string for RTC device path

namespace suspend_sched {

class RtcWake {
public:
    static constexpr const char* kDefaultRtcDevice = "/dev/rtc0";

    explicit RtcWake(std::string rtc_device_path = kDefaultRtcDevice);

    // Sets an RTC wake alarm at `wake_timestamp` and enables alarm interrupts.
    // Returns true on success, false on failure.
    bool set_wake_alarm(std::time_t wake_timestamp) const;

    // Disables RTC alarm interrupts.
    bool disable_alarm() const;

private:
    std::string rtc_device_path_;
};

} // namespace suspend_sched

#endif // RTC_WAKE_HH
