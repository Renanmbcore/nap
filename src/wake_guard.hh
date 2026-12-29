#pragma once

#include <string>

namespace nap {

// Keeps a pending RTC wake alarm armed across suspend and resume.
class WakeGuard {
public:
    // Installs or updates the systemd service running `nap --watch`, then enables
    // and starts it. Safe to call repeatedly.
    static bool ensure_running(std::string& error_out);

    // Listens to logind's PrepareForSleep signal while holding a delay inhibitor and
    // re-arms the alarm. Runs until the bus connection fails, so it only returns false.
    static bool watch(std::string& error_out);
};

} // namespace nap
