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

void handle_signal(int) {
    g_cancelled = 1;
}

} // namespace

namespace suspend_sched {

Scheduler::Scheduler(std::string state_file,
                     DbusSuspend dbus_suspend)
    : state_file_(std::move(state_file)),
      dbus_suspend_(dbus_suspend) {}

bool Scheduler::read_state(pid_t& pid, std::time_t& suspend_epoch) const {
    std::ifstream in(state_file_);
    if (!in.is_open()) {
        return false;
    }
    long long raw_pid = 0;
    long long raw_suspend = 0;
    if (!(in >> raw_pid >> raw_suspend)) {
        return false;
    }
    pid = static_cast<pid_t>(raw_pid);
    suspend_epoch = static_cast<std::time_t>(raw_suspend);
    return pid > 0;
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
    pid_t pid = 0;
    std::time_t suspend_target = 0;
    bool has_state = read_state(pid, suspend_target);

    if (!has_state || !is_process_alive(pid)) {
        remove_state_file();
        std::cout << "No scheduled suspend found.\n";
        return;
    }

    if (kill(pid, SIGTERM) != 0) {
        std::cerr << "Failed to cancel suspend (PID " << pid << "): "
                  << std::strerror(errno) << "\n";
        return;
    }

    for (int i = 0; i < 20; ++i) {
        if (!is_process_alive(pid)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    remove_state_file();

    std::cout << "Scheduled suspend cancelled (was set for "
              << TimeUtil::format_time(suspend_target) << ").\n";
}

void Scheduler::status() const {
    pid_t pid = 0;
    std::time_t suspend_target = 0;
    if (!read_state(pid, suspend_target) || !is_process_alive(pid)) {
        remove_state_file();
        std::cout << "No scheduled suspend active.\n";
        return;
    }

    std::time_t now = std::time(nullptr);
    long long remaining = TimeUtil::seconds_until(suspend_target, now);

    std::cout << "Suspend scheduled for " << TimeUtil::format_time(suspend_target)
              << " (" << remaining << "s remaining, PID " << pid << ").\n";
}

void Scheduler::run_daemon_timer(std::time_t suspend_epoch) const {
    g_cancelled = 0;

    struct sigaction sa{};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);

    while (!g_cancelled) {
        std::time_t now = std::time(nullptr);
        if (now >= suspend_epoch) {
            break;
        }
        long long diff = TimeUtil::seconds_until(suspend_epoch, now);
        long long sleep_chunk = (diff > 5) ? 5 : diff;
        if (sleep_chunk > 0) {
            std::this_thread::sleep_for(std::chrono::seconds(sleep_chunk));
        }
    }

    remove_state_file();

    if (g_cancelled) {
        _exit(0);
    }

    _exit(dbus_suspend_.suspend(true) ? 0 : 1);
}

void Scheduler::schedule_at(std::time_t suspend_epoch) const {
    pid_t existing_pid = 0;
    std::time_t existing_suspend = 0;
    if (read_state(existing_pid, existing_suspend) && is_process_alive(existing_pid)) {
        std::cerr << "A suspend is already scheduled for " << TimeUtil::format_time(existing_suspend)
                  << " (PID " << existing_pid << "). Run with -c first to cancel.\n";
        return;
    }
    remove_state_file();

    std::time_t now = std::time(nullptr);
    long long delay_seconds = TimeUtil::seconds_until(suspend_epoch, now);

    pid_t pid = fork();
    if (pid < 0) {
        std::cerr << "fork() failed: " << std::strerror(errno) << "\n";
        return;
    }

    if (pid > 0) {
        std::string tmp_path = state_file_ + ".tmp." + std::to_string(getpid());
        {
            std::ofstream out(tmp_path, std::ios::trunc);
            out << pid << " " << static_cast<long long>(suspend_epoch) << "\n";
        }
        if (rename(tmp_path.c_str(), state_file_.c_str()) != 0) {
            unlink(tmp_path.c_str());
            kill(pid, SIGTERM);
            std::cerr << "Failed to write state file: " << std::strerror(errno) << "\n";
            return;
        }

        std::cout << "System suspend scheduled for " << TimeUtil::format_time(suspend_epoch)
                  << " (in " << delay_seconds << "s). Use '-c' to cancel.\n";
        return;
    }

    if (setsid() < 0) {
        _exit(1);
    }
    int dev_null = open("/dev/null", O_RDWR);
    if (dev_null >= 0) {
        dup2(dev_null, STDIN_FILENO);
        dup2(dev_null, STDOUT_FILENO);
        dup2(dev_null, STDERR_FILENO);
        if (dev_null > STDERR_FILENO) {
            close(dev_null);
        }
    }

    run_daemon_timer(suspend_epoch);
}

void Scheduler::help() {
    std::cout << "Usage:\n"
              << "  nap <time>                   Schedule suspend (now, +m/m, hh:mm[:ss], s/m/h)\n"
              << "  nap -c                       Cancel a scheduled suspend\n"
              << "  nap -s                       Show current scheduled suspend status\n";
}

} // namespace suspend_sched
