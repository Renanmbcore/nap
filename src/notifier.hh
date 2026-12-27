#pragma once

#include <string>

namespace nap {

enum class NotifyDecision {
    Proceed,
    Skip,
    Delay5m,
};

class Notifier {
public:
    // --nowall: suspend without showing the notification.
    static void set_nowall(bool enabled);
    static bool nowall();

    // Shows a GNOME/KDE notification through notify-send (expire_timeout=0)
    // with Skip and Delay 5m actions, waits up to timeout_seconds, and closes
    // the notification cleanly before returning.
    // Defaults to Proceed on timeout, headless sessions, or D-Bus errors.
    static NotifyDecision prompt_before_suspend(const std::string& summary,
                                                int timeout_seconds,
                                                std::string& error_out);

private:
    static bool nowall_;
};

} // namespace nap
