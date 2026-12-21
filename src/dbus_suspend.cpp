#include "dbus_suspend.hh"

#include "logger.hh"

#include <cstdlib>
#include <sys/wait.h>

namespace nap {

bool DbusSuspend::suspend(std::string& error_out) {
    error_out.clear();

    const char* cmd =
        "gdbus call --system --dest org.freedesktop.login1 "
        "--object-path /org/freedesktop/login1 "
        "--method org.freedesktop.login1.Manager.Suspend true >/dev/null 2>&1";

    Log::verbose("Attempting suspend via logind D-Bus (gdbus)...");
    int status = std::system(cmd);
    if (status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        Log::verbose("Suspend via logind D-Bus succeeded.");
        return true;
    }
    Log::verbose("logind D-Bus call failed; falling back to systemctl suspend...");

    status = std::system("systemctl suspend >/dev/null 2>&1");
    if (status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        Log::verbose("Suspend via systemctl succeeded.");
        return true;
    }

    Log::verbose("systemctl suspend also failed.");
    error_out = "failed to suspend system via logind D-Bus or systemctl.";
    return false;
}

} // namespace nap
