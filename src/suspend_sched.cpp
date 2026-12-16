#include "suspend_sched.hh" // Scheduler class declaration
#include "time_util.hh"     // TimeUtil helpers for formatting and remaining time

#include <cerrno>           // errno values such as ESRCH for process checks
#include <chrono>           // Durations and sleep intervals in cancellation/timer loops
#include <csignal>          // std::sig_atomic_t, sigaction, SIGTERM, SIGINT
#include <cstring>          // std::strerror for formatting POSIX error codes
#include <fcntl.h>          // open() flags (O_RDWR) for redirecting stdio to /dev/null
#include <fstream>          // std::ifstream and std::ofstream for the state file
#include <iostream>         // std::cout and std::cerr for CLI output
#include <thread>           // std::this_thread::sleep_for
#include <unistd.h>         // fork(), setsid(), dup2(), close(), unlink(), getpid()

namespace {

volatile std::sig_atomic_t g_cancelled = 0;

void handle_signal(int /*signal_number*/) {
    g_cancelled = 1;
}

} // namespace

namespace suspend_sched {

Scheduler::Scheduler(std::string state_file_path,
                     DbusSuspend dbus_suspend,
                     RtcWake rtc_wake)
    : state_file_(std::move(state_file_path)),
      dbus_suspend_(dbus_suspend),
      rtc_wake_(std::move(rtc_wake)) {}

bool Scheduler::read_state(pid_t& daemon_pid, std::time_t& suspend_timestamp) const {
    std::ifstream state_stream(state_file_);
    if (!state_stream.is_open()) {
        return false;
    }
    long long raw_pid = 0;
    long long raw_suspend_timestamp = 0;
    if (!(state_stream >> raw_pid >> raw_suspend_timestamp)) {
        return false;
    }
    daemon_pid = static_cast<pid_t>(raw_pid);
    suspend_timestamp = static_cast<std::time_t>(raw_suspend_timestamp);
    return daemon_pid > 0;
}

bool Scheduler::is_process_alive(pid_t pid) const {
    if (pid <= 0) {
        return false;
    }
    if (kill(pid, 0) == 0) {
        return true;
    }
    return errno != ESRCH;
}

void Scheduler::remove_state_file() const {
    unlink(state_file_.c_str());
}

void Scheduler::cancel() const {
    pid_t daemon_pid = 0;
    std::time_t suspend_target = 0;
    bool has_active_state = read_state(daemon_pid, suspend_target);

    if (!has_active_state || !is_process_alive(daemon_pid)) {
        remove_state_file();
        rtc_wake_.disable_alarm();
        std::cout << "No scheduled suspend found.\n";
        return;
    }

    if (kill(daemon_pid, SIGTERM) != 0) {
        std::cerr << "Failed to cancel suspend (PID " << daemon_pid << "): "
                  << std::strerror(errno) << "\n";
        return;
    }

    constexpr int kMaxPollAttempts = 20;
    constexpr auto kPollInterval = std::chrono::milliseconds(50);
    for (int attempt = 0; attempt < kMaxPollAttempts; ++attempt) {
        if (!is_process_alive(daemon_pid)) {
            break;
        }
        std::this_thread::sleep_for(kPollInterval);
    }
    remove_state_file();
    rtc_wake_.disable_alarm();

    std::cout << "Scheduled suspend cancelled (was set for "
              << TimeUtil::format_time(suspend_target) << ").\n";
}

void Scheduler::status() const {
    pid_t daemon_pid = 0;
    std::time_t suspend_target = 0;
    if (!read_state(daemon_pid, suspend_target) || !is_process_alive(daemon_pid)) {
        remove_state_file();
        std::cout << "No scheduled suspend active.\n";
        return;
    }

    std::time_t current_time = std::time(nullptr);
    long long remaining_seconds = TimeUtil::seconds_until(suspend_target, current_time);

    std::cout << "Suspend scheduled for " << TimeUtil::format_time(suspend_target)
              << " (" << remaining_seconds << "s remaining, PID " << daemon_pid << ").\n";
}

void Scheduler::run_daemon_timer(std::time_t suspend_timestamp,
                                 long long wake_delay_seconds,
                                 std::time_t fixed_wake_timestamp) const {
    g_cancelled = 0;

    struct sigaction signal_action{};
    signal_action.sa_handler = handle_signal;
    sigemptyset(&signal_action.sa_mask);
    signal_action.sa_flags = 0;
    sigaction(SIGTERM, &signal_action, nullptr);
    sigaction(SIGINT, &signal_action, nullptr);

    constexpr long long kMaxSleepChunkSeconds = 5;
    while (!g_cancelled) {
        std::time_t current_time = std::time(nullptr);
        if (current_time >= suspend_timestamp) {
            break;
        }
        long long remaining_seconds = TimeUtil::seconds_until(suspend_timestamp, current_time);
        long long sleep_chunk_seconds = (remaining_seconds > kMaxSleepChunkSeconds)
            ? kMaxSleepChunkSeconds
            : remaining_seconds;
        if (sleep_chunk_seconds > 0) {
            std::this_thread::sleep_for(std::chrono::seconds(sleep_chunk_seconds));
        }
    }

    remove_state_file();

    if (g_cancelled) {
        rtc_wake_.disable_alarm();
        _exit(0);
    }

    // Arm the wake alarm right when the system is about to enter suspend
    std::time_t now_at_suspend = std::time(nullptr);
    std::time_t effective_wake_timestamp = 0;
    if (wake_delay_seconds > 0) {
        effective_wake_timestamp = now_at_suspend + static_cast<std::time_t>(wake_delay_seconds);
    } else if (fixed_wake_timestamp > 0) {
        effective_wake_timestamp = fixed_wake_timestamp;
    }

    if (effective_wake_timestamp > 0) {
        if (!rtc_wake_.set_wake_alarm(effective_wake_timestamp)) {
            _exit(1);
        }
    }

    _exit(dbus_suspend_.suspend(true) ? 0 : 1);
}

void Scheduler::schedule_at(std::time_t suspend_timestamp,
                            long long wake_delay_seconds,
                            std::time_t fixed_wake_timestamp) const {
    pid_t existing_pid = 0;
    std::time_t existing_suspend_timestamp = 0;
    if (read_state(existing_pid, existing_suspend_timestamp) && is_process_alive(existing_pid)) {
        std::cerr << "A suspend is already scheduled for " << TimeUtil::format_time(existing_suspend_timestamp)
                  << " (PID " << existing_pid << "). Run with -c first to cancel.\n";
        return;
    }
    remove_state_file();

    std::time_t current_time = std::time(nullptr);
    long long delay_seconds = TimeUtil::seconds_until(suspend_timestamp, current_time);

    pid_t child_pid = fork();
    if (child_pid < 0) {
        std::cerr << "fork() failed: " << std::strerror(errno) << "\n";
        return;
    }

    if (child_pid > 0) {
        std::string temp_state_path = state_file_ + ".tmp." + std::to_string(getpid());
        {
            std::ofstream temp_state_stream(temp_state_path, std::ios::trunc);
            temp_state_stream << child_pid << " " << static_cast<long long>(suspend_timestamp) << "\n";
        }
        if (rename(temp_state_path.c_str(), state_file_.c_str()) != 0) {
            unlink(temp_state_path.c_str());
            kill(child_pid, SIGTERM);
            std::cerr << "Failed to write state file: " << std::strerror(errno) << "\n";
            return;
        }

        if (wake_delay_seconds > 0) {
            std::time_t estimated_wake = suspend_timestamp + static_cast<std::time_t>(wake_delay_seconds);
            std::cout << "The System will sleep in " << delay_seconds << "s ("
                      << TimeUtil::format_time(suspend_timestamp)
                      << ") and will be awaken in " << wake_delay_seconds << "s ("
                      << TimeUtil::format_time(estimated_wake) << "). Use '-c' to cancel.\n";
        } else if (fixed_wake_timestamp > 0) {
            long long wake_in_seconds = TimeUtil::seconds_until(fixed_wake_timestamp, current_time);
            std::cout << "The System will sleep in " << delay_seconds << "s ("
                      << TimeUtil::format_time(suspend_timestamp)
                      << ") and will be awaken in " << wake_in_seconds << "s ("
                      << TimeUtil::format_time(fixed_wake_timestamp) << "). Use '-c' to cancel.\n";
        } else {
            std::cout << "System suspend scheduled for " << TimeUtil::format_time(suspend_timestamp)
                      << " (in " << delay_seconds << "s). Use '-c' to cancel.\n";
        }
        return;
    }

    if (setsid() < 0) {
        _exit(1);
    }
    int null_device_fd = open("/dev/null", O_RDWR);
    if (null_device_fd >= 0) {
        dup2(null_device_fd, STDIN_FILENO);
        dup2(null_device_fd, STDOUT_FILENO);
        dup2(null_device_fd, STDERR_FILENO);
        if (null_device_fd > STDERR_FILENO) {
            close(null_device_fd);
        }
    }

    run_daemon_timer(suspend_timestamp, wake_delay_seconds, fixed_wake_timestamp);
}

void Scheduler::help() {
    std::cout << "Usage:\n"
              << "  nap <time> [--wake <waketime>]   Schedule suspend (now, +m/m, hh:mm[:ss], s/m/h)\n"
              << "  nap -c                           Cancel a scheduled suspend\n"
              << "  nap -s                           Show current scheduled suspend status\n";
}

} // namespace suspend_sched
