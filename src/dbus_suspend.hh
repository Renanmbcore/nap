#ifndef DBUS_SUSPEND_HH
#define DBUS_SUSPEND_HH

namespace suspend_sched {

class DbusSuspend {
public:
    // Invokes org.freedesktop.login1.Manager.Suspend over the system D-Bus
    bool suspend(bool interactive = true) const;
};

} // namespace suspend_sched

#endif // DBUS_SUSPEND_HH
