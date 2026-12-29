#include "wake_guard.hh"

#include "console.hh"
#include "scheduler.hh"
#include "utils.hh"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>
#include <unistd.h>

namespace nap {
namespace {

// --- Sleep watcher ---

constexpr const char* kLogindName = "org.freedesktop.login1";
constexpr const char* kLogindPath = "/org/freedesktop/login1";
constexpr const char* kLogindManager = "org.freedesktop.login1.Manager";

std::string bus_error(const std::string& what, int code) {
    return what + ": " + std::strerror(-code);
}

// A logind delay inhibitor: suspend waits for us until the descriptor is closed
// (or until InhibitDelayMaxSec, 5s by default).
class DelayLock {
public:
    ~DelayLock() { release(); }

    void take(sd_bus* bus) {
        release();

        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        int result = sd_bus_call_method(bus, kLogindName, kLogindPath, kLogindManager, "Inhibit",
                                        &error, &reply, "ssss", "sleep", "nap",
                                        "Re-arm the RTC wake alarm before sleeping", "delay");
        int fd = -1;
        if (result >= 0) {
            result = sd_bus_message_read(reply, "h", &fd);
        }
        if (result >= 0) {
            // The message owns fd. Close-on-exec keeps child commands from holding the lock.
            fd_ = ::fcntl(fd, F_DUPFD_CLOEXEC, 3);
        }
        if (fd_ < 0) {
            Console::warning("Warning: no sleep delay lock; re-arming may race with suspend" +
                             (error.message ? std::string(": ") + error.message : std::string(".")));
        }
        sd_bus_message_unref(reply);
        sd_bus_error_free(&error);
    }

    void release() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
};

void rearm_pending_wake() {
    const std::time_t now = std::time(nullptr);
    std::string error;
    if (!Scheduler::ensure_pending_wake_armed(error)) {
        // Keep going so scheduled crontab wakes are still reconciled and re-armed.
        Console::warning("Warning: could not re-arm the RTC wake alarm: " + error);
    }
    Scheduler::reconcile_expired_one_shots(now);
    Scheduler::sync_wake_alarm_to_next_occurrence(now);
}

struct Watcher {
    sd_bus* bus = nullptr;
    DelayLock lock;
};

int on_prepare_for_sleep(sd_bus_message* message, void* userdata, sd_bus_error*) {
    auto& watcher = *static_cast<Watcher*>(userdata);
    int going_to_sleep = 0;
    if (sd_bus_message_read(message, "b", &going_to_sleep) < 0) {
        Console::warning("Warning: unreadable PrepareForSleep signal.");
        return 0;
    }

    Console::verbose(going_to_sleep ? "System is about to sleep." : "System resumed.");
    rearm_pending_wake();
    if (going_to_sleep) {
        watcher.lock.release(); // let the suspend continue
    } else {
        watcher.lock.take(watcher.bus);
    }
    return 0;
}

int run(Watcher& watcher, std::string& error_out) {
    int result = sd_bus_match_signal(watcher.bus, nullptr, kLogindName, kLogindPath,
                                     kLogindManager, "PrepareForSleep", on_prepare_for_sleep,
                                     &watcher);
    if (result < 0) {
        error_out = bus_error("failed to subscribe to PrepareForSleep", result);
        return result;
    }

    watcher.lock.take(watcher.bus);
    // Covers a reboot, or an alarm cleared while the watcher was not running.
    rearm_pending_wake();
    Console::verbose("Watching for sleep and resume.");
    sd_notify(0, "READY=1"); // lets `systemctl start` wait until we are listening

    while (true) {
        result = sd_bus_process(watcher.bus, nullptr);
        if (result == 0) {
            result = sd_bus_wait(watcher.bus, UINT64_MAX);
        }
        if (result < 0 && result != -EINTR) {
            error_out = bus_error("lost the system D-Bus connection", result);
            return result;
        }
    }
}

// --- systemd service ---

constexpr const char* kSystemdRuntimeDir = "/run/systemd/system";
constexpr const char* kUnitPath = "/etc/systemd/system/nap-wake-guard.service";
constexpr const char* kUnitName = "nap-wake-guard.service";

std::string unit_quote(const std::string& text) {
    std::string quoted = "\"";
    for (char ch : text) {
        if (ch == '"' || ch == '\\') {
            quoted += '\\';
        }
        quoted += ch;
    }
    return quoted + "\"";
}

std::string unit_text(const std::string& binary) {
    return "# Written by nap; local edits are overwritten.\n"
           "[Unit]\n"
           "Description=Re-arm nap's RTC wake alarm around suspend\n"
           "After=systemd-logind.service\n"
           "\n"
           "[Service]\n"
           "Type=notify\n"
           "ExecStart=" + unit_quote(binary) + " --watch --verbose\n"
           "Restart=on-failure\n"
           "RestartSec=5\n"
           "TimeoutStartSec=15\n"
           "\n"
           "[Install]\n"
           "WantedBy=multi-user.target\n";
}

bool systemctl(const std::string& arguments, std::string& error_out) {
    if (Utils::command_succeeds("systemctl " + arguments + " >/dev/null 2>&1")) {
        return true;
    }
    error_out = "systemctl " + arguments + " failed.";
    return false;
}

} // namespace

bool WakeGuard::ensure_running(std::string& error_out) {
    error_out.clear();
    if (!std::filesystem::is_directory(kSystemdRuntimeDir)) {
        error_out = "systemd is not running.";
        return false;
    }

    std::error_code code;
    const auto binary = std::filesystem::read_symlink("/proc/self/exe", code);
    if (code) {
        error_out = "cannot find the path of the nap binary.";
        return false;
    }

    const std::string wanted = unit_text(binary.string());
    std::ifstream in(kUnitPath);
    const std::string current((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    const bool changed = current != wanted;

    if (changed) {
        Console::verbose(std::string("Writing ") + kUnitPath);
        std::ofstream out(kUnitPath, std::ios::trunc);
        out << wanted;
        out.flush();
        if (!out.good()) {
            error_out = std::string("failed to write ") + kUnitPath + ".";
            return false;
        }
        out.close();
        if (!systemctl("daemon-reload", error_out)) {
            return false;
        }
    }

    // A changed unit needs a restart; otherwise start does nothing if it is already running.
    return systemctl(std::string("enable ") + kUnitName, error_out) &&
           systemctl(std::string(changed ? "restart " : "start ") + kUnitName, error_out);
}

bool WakeGuard::watch(std::string& error_out) {
    error_out.clear();
    Watcher watcher;
    const int result = sd_bus_open_system(&watcher.bus);
    if (result < 0) {
        error_out = bus_error("failed to connect to the system D-Bus", result);
        return false;
    }
    const int rc = run(watcher, error_out);
    watcher.lock.release();
    sd_bus_flush_close_unref(watcher.bus);
    return rc >= 0;
}

} // namespace nap
