#include "rtc_wake.hh"         // RtcWake class declaration
#include "timezone_manager.hh" // TimezoneManager for RTC clock mode & tm conversion

#include <cerrno>       // errno and EINVAL / ENOTTY
#include <cstring>      // std::strerror
#include <ctime>        // std::tm
#include <fcntl.h>      // open(), O_RDWR
#include <iostream>     // std::cerr
#include <linux/rtc.h>  // struct rtc_wkalrm, struct rtc_time, RTC_WKALM_SET, RTC_ALM_SET, RTC_AIE_ON, RTC_AIE_OFF
#include <sys/ioctl.h>  // ioctl()
#include <unistd.h>     // close()

namespace suspend_sched {

RtcWake::RtcWake(std::string rtc_device_path)
    : rtc_device_path_(std::move(rtc_device_path)) {}

bool RtcWake::set_wake_alarm(std::time_t wake_timestamp) const {
    if (wake_timestamp <= 0) {
        std::cerr << "Invalid wake timestamp: " << wake_timestamp << "\n";
        return false;
    }

    TimezoneManager tz_manager;
    RtcClockMode rtc_mode = tz_manager.detect_rtc_clock_mode(RtcClockMode::Local);

    std::tm rtc_tm{};
    if (!tz_manager.to_rtc_tm(wake_timestamp, rtc_mode, rtc_tm)) {
        std::cerr << "Failed to convert wake timestamp to RTC tm\n";
        return false;
    }

    int rtc_fd = open(rtc_device_path_.c_str(), O_RDWR);
    if (rtc_fd < 0) {
        std::cerr << "Failed to open RTC device '" << rtc_device_path_
                  << "': " << std::strerror(errno) << "\n";
        return false;
    }

    struct rtc_wkalrm wkalrm{};
    wkalrm.enabled = 1;
    wkalrm.pending = 0;
    wkalrm.time.tm_sec = rtc_tm.tm_sec;
    wkalrm.time.tm_min = rtc_tm.tm_min;
    wkalrm.time.tm_hour = rtc_tm.tm_hour;
    wkalrm.time.tm_mday = rtc_tm.tm_mday;
    wkalrm.time.tm_mon = rtc_tm.tm_mon;
    wkalrm.time.tm_year = rtc_tm.tm_year;
    wkalrm.time.tm_wday = -1;
    wkalrm.time.tm_yday = -1;
    wkalrm.time.tm_isdst = -1;

    bool alarm_set = false;
    if (ioctl(rtc_fd, RTC_WKALM_SET, &wkalrm) == 0) {
        alarm_set = true;
    } else if (errno == ENOTTY || errno == EINVAL) {
        // Fallback for RTC drivers that only support legacy RTC_ALM_SET + RTC_AIE_ON
        if (ioctl(rtc_fd, RTC_ALM_SET, &wkalrm.time) == 0 &&
            ioctl(rtc_fd, RTC_AIE_ON, 0) == 0) {
            alarm_set = true;
        }
    }

    if (!alarm_set) {
        std::cerr << "Failed to set RTC wake alarm on '" << rtc_device_path_
                  << "': " << std::strerror(errno) << "\n";
        close(rtc_fd);
        return false;
    }

    close(rtc_fd);
    return true;
}

bool RtcWake::disable_alarm() const {
    int rtc_fd = open(rtc_device_path_.c_str(), O_RDWR);
    if (rtc_fd < 0) {
        std::cerr << "Failed to open RTC device '" << rtc_device_path_
                  << "': " << std::strerror(errno) << "\n";
        return false;
    }

    struct rtc_wkalrm wkalrm{};
    wkalrm.enabled = 0;
    bool disabled = (ioctl(rtc_fd, RTC_WKALM_SET, &wkalrm) == 0) ||
                    (ioctl(rtc_fd, RTC_AIE_OFF, 0) == 0);

    if (!disabled) {
        std::cerr << "Failed to disable RTC alarm on '" << rtc_device_path_
                  << "': " << std::strerror(errno) << "\n";
    }

    close(rtc_fd);
    return disabled;
}

} // namespace suspend_sched
