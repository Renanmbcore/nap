#include "rtc_wake.hh"

#include "logger.hh"

#include <ctime>
#include <fstream>
#include <string>

namespace nap {

namespace {

constexpr const char* kWakeAlarmPath = "/sys/class/rtc/rtc0/wakealarm";

bool write_sysfs(const char* value, std::string& error_out) {
    Log::verbose(std::string("Writing '") + value + "' to " + kWakeAlarmPath);
    std::ofstream out(kWakeAlarmPath);
    if (!out.is_open()) {
        error_out = "failed to open /sys/class/rtc/rtc0/wakealarm (check permissions).";
        Log::verbose("Failed to open sysfs wakealarm path.");
        return false;
    }
    out << value << '\n';
    out.flush();
    if (!out.good()) {
        error_out = "failed to write /sys/class/rtc/rtc0/wakealarm.";
        Log::verbose("Failed while writing to sysfs wakealarm path.");
        return false;
    }
    return true;
}

} // namespace

bool RtcWake::clear_alarm(std::string& error_out) {
    error_out.clear();
    Log::verbose("Clearing existing RTC wake alarm.");
    return write_sysfs("0", error_out);
}

bool RtcWake::set_alarm(std::time_t wake_time, std::string& error_out) {
    error_out.clear();
    if (wake_time <= 0) {
        error_out = "invalid RTC wake timestamp.";
        return false;
    }

    const std::time_t now = std::time(nullptr);
    if (wake_time <= now) {
        error_out = "RTC wake timestamp is in the past or already due.";
        Log::verbose("Rejected stale RTC wake timestamp " +
                     std::to_string(static_cast<long long>(wake_time)) +
                     " (now=" + std::to_string(static_cast<long long>(now)) + ").");
        return false;
    }

    // Shift by local UTC offset because rtc0 stores local wall-clock time
    std::tm local_tm{};
    if (::localtime_r(&wake_time, &local_tm) == nullptr) {
        error_out = "failed to convert wake time to local time.";
        return false;
    }
    const std::time_t rtc_epoch = wake_time + local_tm.tm_gmtoff;

    std::string clear_err;
    if (!clear_alarm(clear_err)) {
        Log::warning("Warning: could not clear previous RTC alarm: " + clear_err);
    }

    const std::string val = std::to_string(static_cast<long long>(rtc_epoch));
    Log::verbose("Setting RTC wake alarm to epoch " + val +
                 " (utc_epoch=" + std::to_string(static_cast<long long>(wake_time)) +
                 ", gmtoff=" + std::to_string(local_tm.tm_gmtoff) + ")");
    return write_sysfs(val.c_str(), error_out);
}

} // namespace nap
