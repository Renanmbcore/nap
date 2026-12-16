#ifndef SUSPEND_SCHED_HH
#define SUSPEND_SCHED_HH

#include "dbus_suspend.hh" // DbusSuspend dependency for executing system suspend
#include "rtc_wake.hh"     // RtcWake dependency for managing RTC wake alarms

#include <ctime>       // std::time_t for suspend timestamps
#include <string>      // std::string for state file path
#include <sys/types.h> // pid_t for daemon process IDs

namespace suspend_sched {

class Scheduler {
public:
    static constexpr const char* kDefaultStateFile = "/tmp/nap.state";

    // Constructs a Scheduler with optional state file path, DbusSuspend, and RtcWake
    explicit Scheduler(std::string state_file_path = kDefaultStateFile,
                       DbusSuspend dbus_suspend = DbusSuspend{},
                       RtcWake rtc_wake = RtcWake{});

    // Schedules a background suspend timer at `suspend_timestamp`.
    // If `wake_delay_seconds > 0`, arms the RTC wake alarm for `actual_suspend_time + wake_delay_seconds`
    // right before suspending (or at `fixed_wake_timestamp` if `fixed_wake_timestamp > 0`).
    void schedule_at(std::time_t suspend_timestamp,
                     long long wake_delay_seconds = 0,
                     std::time_t fixed_wake_timestamp = 0) const;

    // Cancels a running scheduled suspend and disables any active RTC wake alarm
    void cancel() const;

    // Prints current scheduled suspend status
    void status() const;

    // Prints CLI usage information for `nap`
    static void help();

private:
    bool read_state(pid_t& daemon_pid, std::time_t& suspend_timestamp) const;
    bool is_process_alive(pid_t pid) const;
    void remove_state_file() const;
    void run_daemon_timer(std::time_t suspend_timestamp,
                          long long wake_delay_seconds,
                          std::time_t fixed_wake_timestamp) const;

    std::string state_file_;
    DbusSuspend dbus_suspend_;
    RtcWake rtc_wake_;
};

} // namespace suspend_sched

#endif // SUSPEND_SCHED_HH
