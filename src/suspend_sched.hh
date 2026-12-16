#ifndef SUSPEND_SCHED_HH
#define SUSPEND_SCHED_HH

#include "dbus_suspend.hh" // DbusSuspend dependency for executing system suspend

#include <ctime>       // std::time_t for suspend timestamps
#include <string>      // std::string for state file path
#include <sys/types.h> // pid_t for daemon process IDs

namespace suspend_sched {

class Scheduler {
public:
    static constexpr const char* kDefaultStateFile = "/tmp/nap.state";

    // Constructs a Scheduler with optional state file path and DbusSuspend
    explicit Scheduler(std::string state_file_path = kDefaultStateFile,
                       DbusSuspend dbus_suspend = DbusSuspend{});

    // Schedules a background suspend timer at `suspend_timestamp`
    void schedule_at(std::time_t suspend_timestamp) const;

    // Cancels a running scheduled suspend
    void cancel() const;

    // Prints current scheduled suspend status
    void status() const;

    // Prints CLI usage information for `nap`
    static void help();

private:
    bool read_state(pid_t& daemon_pid, std::time_t& suspend_timestamp) const;
    bool is_process_alive(pid_t pid) const;
    void remove_state_file() const;
    void run_daemon_timer(std::time_t suspend_timestamp) const;

    std::string state_file_;
    DbusSuspend dbus_suspend_;
};

} // namespace suspend_sched

#endif // SUSPEND_SCHED_HH
