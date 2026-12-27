#include "notifier.hh"

#include "console.hh"
#include "utils.hh"

#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace nap {
namespace {

struct SessionEnv {
    std::string uid;
    std::string user;
    std::string runtime_dir;
    std::string dbus_address;
    std::string desktop;
};

std::string read_env_from_pid(const std::string& pid, const std::string& key) {
    const std::string path = "/proc/" + pid + "/environ";
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return {};
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string needle = key + "=";
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t end = content.find('\0', pos);
        const std::string entry =
            content.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (Utils::starts_with(entry, needle)) {
            return entry.substr(needle.size());
        }
        if (end == std::string::npos) {
            break;
        }
        pos = end + 1;
    }
    return {};
}

std::string run_cmd_trimmed(const std::string& cmd) {
    int code = 0;
    return Utils::trim(Utils::capture_output(cmd, code));
}

bool find_active_session(SessionEnv& out) {
    int code = 0;
    const std::string sessions = Utils::capture_output(
        "loginctl list-sessions --no-legend 2>/dev/null", code);
    if (code != 0 || sessions.empty()) {
        return false;
    }

    std::istringstream iss(sessions);
    std::string line;
    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        std::string sid, uid, user, seat, tty;
        if (!(ls >> sid >> uid >> user)) {
            continue;
        }
        const std::string active = run_cmd_trimmed(
            "loginctl show-session " + Utils::shell_quote(sid) + " -p Active --value 2>/dev/null");
        const std::string type = run_cmd_trimmed(
            "loginctl show-session " + Utils::shell_quote(sid) + " -p Type --value 2>/dev/null");
        if (active != "yes" || (type != "wayland" && type != "x11")) {
            continue;
        }

        const std::string leader = run_cmd_trimmed(
            "loginctl show-session " + Utils::shell_quote(sid) + " -p Leader --value 2>/dev/null");
        const std::string desktop = run_cmd_trimmed(
            "loginctl show-session " + Utils::shell_quote(sid) + " -p Desktop --value 2>/dev/null");

        std::string runtime_dir = "/run/user/" + uid;
        std::string dbus_addr;
        if (!leader.empty()) {
            const std::string env_rt = read_env_from_pid(leader, "XDG_RUNTIME_DIR");
            if (!env_rt.empty()) {
                runtime_dir = env_rt;
            }
            dbus_addr = read_env_from_pid(leader, "DBUS_SESSION_BUS_ADDRESS");
        }
        if (dbus_addr.empty()) {
            const std::string bus_path = runtime_dir + "/bus";
            if (std::filesystem::exists(bus_path)) {
                dbus_addr = "unix:path=" + bus_path;
            }
        }
        if (dbus_addr.empty()) {
            continue;
        }

        out = SessionEnv{uid, user, runtime_dir, dbus_addr, desktop};
        return true;
    }
    return false;
}

std::string build_user_prefix(const SessionEnv& env) {
    std::ostringstream cmd;
    if (!env.user.empty() && ::geteuid() == 0) {
        cmd << "runuser -u " << Utils::shell_quote(env.user) << " -- env ";
    } else {
        cmd << "env ";
    }
    cmd << "XDG_RUNTIME_DIR=" << Utils::shell_quote(env.runtime_dir) << ' '
        << "DBUS_SESSION_BUS_ADDRESS=" << Utils::shell_quote(env.dbus_address) << ' ';
    return cmd.str();
}

// notify-send prints the notification ID (-p), then the key of the clicked action.
void parse_notify_output(const std::string& text,
                         std::string& id_out,
                         NotifyDecision& decision_out) {
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        // Ignore a line that has not fully arrived.
        if (iss.eof()) {
            break;
        }
        const std::string value = Utils::trim(line);
        if (value == "skip") {
            decision_out = NotifyDecision::Skip;
        } else if (value == "delay") {
            decision_out = NotifyDecision::Delay5m;
        } else if (id_out.empty() && Utils::is_all_digits(value)) {
            id_out = value;
        }
    }
}

std::string extract_extra_lines(const std::string& summary) {
    const std::size_t nl = summary.find('\n');
    if (nl == std::string::npos) {
        return {};
    }
    return summary.substr(nl); // keeps leading '\n'
}

void kill_process_group(pid_t& pid) {
    if (pid <= 0) {
        return;
    }

    ::kill(-pid, SIGTERM);
    int status = 0;
    for (int i = 0; i < 20; ++i) {
        const pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid || (w < 0 && errno == ECHILD)) {
            pid = -1;
            return;
        }
        ::usleep(50 * 1000);
    }

    ::kill(-pid, SIGKILL);
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            break;
        }
    }
    pid = -1;
}

} // namespace

bool Notifier::nowall_ = false;

void Notifier::set_nowall(bool enabled) {
    nowall_ = enabled;
}

bool Notifier::nowall() {
    return nowall_;
}

NotifyDecision Notifier::prompt_before_suspend(const std::string& summary,
                                               int timeout_seconds,
                                               std::string& error_out) {
    error_out.clear();

    if (nowall_) {
        return NotifyDecision::Proceed;
    }

    SessionEnv env;
    if (!find_active_session(env)) {
        Console::verbose("No active GNOME/KDE session found; skipping pre-suspend notification.");
        // Still wait, or the suspend would come early.
        std::this_thread::sleep_for(std::chrono::seconds(timeout_seconds));
        return NotifyDecision::Proceed;
    }

    Console::verbose("Sending resident pre-suspend notification to " + env.user +
                     " (" + env.desktop + ") for " + std::to_string(timeout_seconds) + "s...");

    const std::string prefix = build_user_prefix(env);
    const std::string body =
        "System will suspend in " + std::to_string(timeout_seconds) + "s" +
        extract_extra_lines(summary);

    // GNOME and KDE report a click only to the connection that sent the
    // notification, so notify-send has to stay running until it is answered.
    const std::string notify_cmd =
        prefix + "stdbuf -oL notify-send --app-name=nap --icon=dialog-sleep --urgency=critical "
                 "--expire-time=0 --hint=string:desktop-entry:nap --print-id "
                 "--action=skip=Skip --action=" + Utils::shell_quote("delay=Delay 5m") +
        " nap " + Utils::shell_quote(body) + " 2>&1";

    int pipefd[2]{-1, -1};
    if (::pipe(pipefd) != 0) {
        error_out = "failed to create the notification pipe.";
        return NotifyDecision::Proceed;
    }

    pid_t mon_pid = ::fork();
    if (mon_pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        error_out = "failed to start notify-send.";
        return NotifyDecision::Proceed;
    }

    if (mon_pid == 0) {
        ::setpgid(0, 0);
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);
        ::execl("/bin/sh", "sh", "-c", notify_cmd.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }

    ::setpgid(mon_pid, mon_pid);
    ::close(pipefd[1]);
    const int fd = pipefd[0];

    std::string captured;
    std::string notif_id;
    NotifyDecision decision = NotifyDecision::Proceed;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);

    while (std::chrono::steady_clock::now() < deadline) {
        const auto now = std::chrono::steady_clock::now();
        const auto remaining_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        if (remaining_ms <= 0) {
            break;
        }

        const int poll_ms = static_cast<int>(std::min<long long>(remaining_ms, 250));
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int ready = ::poll(&pfd, 1, poll_ms);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready > 0 && (pfd.revents & POLLIN) != 0) {
            std::array<char, 4096> buf{};
            const ssize_t n = ::read(fd, buf.data(), buf.size());
            if (n <= 0) {
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                // notify-send has exited: dismissed, or it failed.
                break;
            }
            captured.append(buf.data(), static_cast<std::size_t>(n));
            parse_notify_output(captured, notif_id, decision);
            if (decision != NotifyDecision::Proceed) {
                break;
            }
        }
    }

    // Dismissing the notification must not bring the suspend forward.
    if (decision == NotifyDecision::Proceed) {
        std::this_thread::sleep_until(deadline);
    }
    if (notif_id.empty()) {
        error_out = "notification failed (needs notify-send from libnotify 0.8 or newer): " +
                    Utils::trim(captured);
    }

    if (!notif_id.empty()) {
        const std::string close_redir = Console::is_verbose() ? "2>&1" : ">/dev/null 2>&1";
        const std::string close_cmd =
            prefix + "gdbus call --session --dest org.freedesktop.Notifications "
                     "--object-path /org/freedesktop/Notifications "
                     "--method org.freedesktop.Notifications.CloseNotification " +
            notif_id + " " + close_redir;
        int close_rc = 0;
        const std::string close_out = Utils::trim(Utils::capture_output(close_cmd, close_rc));
        Console::verbose("CloseNotification(" + notif_id + ") rc=" + std::to_string(close_rc) +
                         (close_out.empty() ? "" : " out=" + close_out));
    }

    ::close(fd);
    Console::verbose("Closing notify-send process group...");
    kill_process_group(mon_pid);
    Console::verbose("notify-send process group closed.");

    return decision;
}

} // namespace nap
