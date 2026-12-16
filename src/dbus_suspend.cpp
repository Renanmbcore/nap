#include "dbus_suspend.hh" // DbusSuspend class declaration

#include <cstring>          // std::strerror for formatting negative errno values from sd-bus
#include <iostream>         // std::cerr for D-Bus connection and invocation errors
#include <systemd/sd-bus.h> // sd-bus C API for system bus and org.freedesktop.login1 calls

namespace suspend_sched {

bool DbusSuspend::suspend(bool interactive) const {
    sd_bus* bus = nullptr;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message* reply = nullptr;

    int rc = sd_bus_open_system(&bus);
    if (rc < 0) {
        std::cerr << "Failed to connect to system D-Bus: " << std::strerror(-rc) << "\n";
        return false;
    }

    int interactive_flag = interactive ? 1 : 0;

    // org.freedesktop.login1.Manager.Suspend takes a single boolean "interactive" argument
    rc = sd_bus_call_method(
        bus,
        "org.freedesktop.login1",
        "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager",
        "Suspend",
        &error,
        &reply,
        "b",
        interactive_flag
    );

    bool ok = (rc >= 0);
    if (!ok) {
        std::cerr << "D-Bus Suspend failed: "
                  << (error.message ? error.message : std::strerror(-rc)) << "\n";
    }

    sd_bus_error_free(&error);
    sd_bus_message_unref(reply);
    sd_bus_unref(bus);
    return ok;
}

} // namespace suspend_sched
