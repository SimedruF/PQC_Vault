#include "SystemLockMonitor.h"

#ifdef PQCWALLET_HAVE_DBUS

#include <string>

#include <dbus/dbus.h>
#include <unistd.h>

namespace {

constexpr const char* LOGIN_NAME = "org.freedesktop.login1";
constexpr const char* LOGIN_PATH = "/org/freedesktop/login1";
constexpr const char* LOGIN_MANAGER = "org.freedesktop.login1.Manager";
constexpr const char* LOGIN_SESSION = "org.freedesktop.login1.Session";

DBusConnection* Connect(DBusBusType type) {
    DBusConnection* connection = dbus_bus_get_private(type, nullptr);
    if (connection != nullptr) {
        dbus_connection_set_exit_on_disconnect(connection, FALSE);
    }
    return connection;
}

void Disconnect(DBusConnection*& connection) {
    if (connection != nullptr) {
        dbus_connection_close(connection);
        dbus_connection_unref(connection);
        connection = nullptr;
    }
}

// Returns the next message without waiting, or null.
DBusMessage* NextMessage(DBusConnection*& connection) {
    if (connection == nullptr) {
        return nullptr;
    }
    const bool connected = dbus_connection_read_write(connection, 0);
    DBusMessage* message = dbus_connection_pop_message(connection);
    if (message == nullptr && !connected) {
        Disconnect(connection);
    }
    return message;
}

bool ReadBoolean(DBusMessage* message, bool& value) {
    dbus_bool_t argument = FALSE;
    if (!dbus_message_get_args(message, nullptr, DBUS_TYPE_BOOLEAN, &argument,
                               DBUS_TYPE_INVALID)) {
        return false;
    }
    value = argument;
    return true;
}

// The same signal is sent by KDE and GNOME, and by Xfce, Cinnamon and MATE under
// their own interface names.
bool IsScreenSaverInterface(const char* interface) {
    const std::string name = interface != nullptr ? interface : "";
    const std::string suffix = ".ScreenSaver";
    return name.size() > suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

struct SystemLockMonitor::Impl {
    DBusConnection* system = nullptr;
    DBusConnection* session = nullptr;
    dbus_uint32_t inhibit_serial = 0;
    int inhibit_fd = -1;
    bool suspend_pending = false;

    // Asks logind to wait for us before a suspend. The answer arrives in Poll().
    void RequestSuspendDelay() {
        if (system == nullptr) {
            return;
        }
        DBusMessage* call = dbus_message_new_method_call(LOGIN_NAME, LOGIN_PATH,
                                                         LOGIN_MANAGER, "Inhibit");
        const char* what = "sleep";
        const char* who = "PQC Wallet";
        const char* why = "Lock the vault before suspending";
        const char* mode = "delay";
        if (call != nullptr &&
            dbus_message_append_args(call, DBUS_TYPE_STRING, &what, DBUS_TYPE_STRING, &who,
                                     DBUS_TYPE_STRING, &why, DBUS_TYPE_STRING, &mode,
                                     DBUS_TYPE_INVALID)) {
            dbus_connection_send(system, call, &inhibit_serial);
            dbus_connection_flush(system);
        }
        if (call != nullptr) {
            dbus_message_unref(call);
        }
    }

    void ReleaseSuspendDelay() {
        if (inhibit_fd >= 0) {
            close(inhibit_fd);
            inhibit_fd = -1;
        }
    }

    std::optional<LockReason> Handle(DBusMessage* message) {
        bool active = false;
        if (inhibit_serial != 0 && dbus_message_get_reply_serial(message) == inhibit_serial) {
            inhibit_serial = 0;
            int fd = -1;
            if (dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_METHOD_RETURN &&
                dbus_message_get_args(message, nullptr, DBUS_TYPE_UNIX_FD, &fd,
                                      DBUS_TYPE_INVALID)) {
                ReleaseSuspendDelay();
                inhibit_fd = fd;
            }
        } else if (dbus_message_is_signal(message, LOGIN_MANAGER, "PrepareForSleep") &&
                   ReadBoolean(message, active)) {
            if (active) {
                suspend_pending = true;
                return LockReason::Suspend;
            }
            RequestSuspendDelay(); // Resumed: the previous delay has been used up
        } else if (dbus_message_is_signal(message, LOGIN_SESSION, "Lock")) {
            return LockReason::ScreenLock;
        } else if (dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_SIGNAL &&
                   dbus_message_has_member(message, "ActiveChanged") &&
                   IsScreenSaverInterface(dbus_message_get_interface(message)) &&
                   ReadBoolean(message, active) && active) {
            return LockReason::ScreenLock;
        }
        return std::nullopt;
    }
};

SystemLockMonitor::SystemLockMonitor() : impl_(std::make_unique<Impl>()) {
    // Without an error argument the match requests do not wait for an answer.
    impl_->system = Connect(DBUS_BUS_SYSTEM);
    if (impl_->system != nullptr) {
        dbus_bus_add_match(impl_->system,
                           "type='signal',sender='org.freedesktop.login1',"
                           "interface='org.freedesktop.login1.Manager',"
                           "member='PrepareForSleep'", nullptr);
        dbus_bus_add_match(impl_->system,
                           "type='signal',sender='org.freedesktop.login1',"
                           "interface='org.freedesktop.login1.Session',member='Lock'", nullptr);
        impl_->RequestSuspendDelay();
    }
    // Any program of this user can send this signal, but it can only cause a lock.
    impl_->session = Connect(DBUS_BUS_SESSION);
    if (impl_->session != nullptr) {
        dbus_bus_add_match(impl_->session, "type='signal',member='ActiveChanged'", nullptr);
        dbus_connection_flush(impl_->session);
    }
}

SystemLockMonitor::~SystemLockMonitor() {
    impl_->ReleaseSuspendDelay();
    Disconnect(impl_->system);
    Disconnect(impl_->session);
}

bool SystemLockMonitor::IsSupported() { return true; }

std::optional<LockReason> SystemLockMonitor::Poll() {
    for (DBusConnection** connection : {&impl_->system, &impl_->session}) {
        while (DBusMessage* message = NextMessage(*connection)) {
            const std::optional<LockReason> reason = impl_->Handle(message);
            dbus_message_unref(message);
            if (reason) {
                return reason;
            }
        }
    }
    return std::nullopt;
}

void SystemLockMonitor::AllowSuspend() {
    if (impl_->suspend_pending) {
        impl_->suspend_pending = false;
        impl_->ReleaseSuspendDelay();
    }
}

bool SystemLockMonitor::HoldsSuspendDelay() const { return impl_->inhibit_fd >= 0; }

#else

struct SystemLockMonitor::Impl {};

SystemLockMonitor::SystemLockMonitor() = default;
SystemLockMonitor::~SystemLockMonitor() = default;
bool SystemLockMonitor::IsSupported() { return false; }
std::optional<LockReason> SystemLockMonitor::Poll() { return std::nullopt; }
void SystemLockMonitor::AllowSuspend() {}
bool SystemLockMonitor::HoldsSuspendDelay() const { return false; }

#endif
