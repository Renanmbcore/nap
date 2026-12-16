#include "dbus_suspend.hh" // DbusSuspend class declaration

#include <cstring>          // std::strerror for formatting negative errno values from sd-bus
#include <iostream>         // std::cerr for D-Bus connection and invocation errors
#include <systemd/sd-bus.h> // sd-bus C API for system bus and org.freedesktop.login1 calls

namespace suspend_sched {

bool DbusSuspend::suspend(bool interactive) const {
    sd_bus* system_bus = nullptr;
    sd_bus_error dbus_error = SD_BUS_ERROR_NULL;
    sd_bus_message* reply_message = nullptr;

    int call_status = sd_bus_open_system(&system_bus);
    if (call_status < 0) {
        std::cerr << "Failed to connect to system D-Bus: " << std::strerror(-call_status) << "\n";
        return false;
    }

    int interactive_flag = interactive ? 1 : 0;

    // org.freedesktop.login1.Manager.Suspend takes a single boolean "interactive" argument
    call_status = sd_bus_call_method(
        system_bus,
        "org.freedesktop.login1",
        "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager",
        "Suspend",
        &dbus_error,
        &reply_message,
        "b",
        interactive_flag
    );

    bool suspend_succeeded = (call_status >= 0);
    if (!suspend_succeeded) {
        std::cerr << "D-Bus Suspend failed: "
                  << (dbus_error.message ? dbus_error.message : std::strerror(-call_status)) << "\n";
    }

    sd_bus_error_free(&dbus_error);
    sd_bus_message_unref(reply_message);
    sd_bus_unref(system_bus);
    return suspend_succeeded;
}

} // namespace suspend_sched
