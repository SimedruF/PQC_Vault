// Simulates logind and the desktop on a private bus. Run it with dbus-run-session.

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include <dbus/dbus.h>
#include <fcntl.h>
#include <unistd.h>

#include "SystemLockMonitor.h"

namespace {

int failures = 0;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

template <typename Predicate>
bool WaitFor(Predicate predicate) {
    for (int i = 0; i < 300; ++i) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

void Emit(DBusConnection* bus, const char* path, const char* interface, const char* member,
          const bool* value) {
    DBusMessage* message = dbus_message_new_signal(path, interface, member);
    if (value != nullptr) {
        const dbus_bool_t argument = *value;
        dbus_message_append_args(message, DBUS_TYPE_BOOLEAN, &argument, DBUS_TYPE_INVALID);
    }
    dbus_connection_send(bus, message, nullptr);
    dbus_connection_flush(bus);
    dbus_message_unref(message);
}

// Answers one Inhibit call and returns the read end of the pipe that was handed over.
int AnswerInhibit(DBusConnection* bus) {
    int readEnd = -1;
    WaitFor([&] {
        dbus_connection_read_write(bus, 0);
        while (DBusMessage* message = dbus_connection_pop_message(bus)) {
            int ends[2] = {-1, -1};
            if (dbus_message_is_method_call(message, "org.freedesktop.login1.Manager",
                                            "Inhibit") && pipe(ends) == 0) {
                DBusMessage* reply = dbus_message_new_method_return(message);
                dbus_message_append_args(reply, DBUS_TYPE_UNIX_FD, &ends[1], DBUS_TYPE_INVALID);
                dbus_connection_send(bus, reply, nullptr);
                dbus_connection_flush(bus);
                dbus_message_unref(reply);
                close(ends[1]);
                fcntl(ends[0], F_SETFL, O_NONBLOCK);
                readEnd = ends[0];
            }
            dbus_message_unref(message);
        }
        return readEnd >= 0;
    });
    return readEnd;
}

// End of file means that nobody holds the delay any more.
bool DelayReleased(int readEnd) {
    char byte = 0;
    return read(readEnd, &byte, 1) == 0;
}

} // namespace

int main() {
    const char* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (address == nullptr) {
        std::cerr << "Run with dbus-run-session" << std::endl;
        return EXIT_FAILURE;
    }
    // The monitor must not reach the real system bus during the test.
    setenv("DBUS_SYSTEM_BUS_ADDRESS", address, 1);

    DBusConnection* desktop = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
    Check(desktop != nullptr &&
              dbus_bus_request_name(desktop, "org.freedesktop.login1", 0, nullptr) ==
                  DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER,
          "simulated login service started");
    if (desktop == nullptr) return EXIT_FAILURE;
    dbus_connection_set_exit_on_disconnect(desktop, FALSE);

    {
        SystemLockMonitor monitor;
        const auto next = [&monitor] {
            std::optional<LockReason> reason;
            WaitFor([&] { return (reason = monitor.Poll()).has_value(); });
            return reason;
        };
        constexpr const char* login = "/org/freedesktop/login1";
        constexpr const char* manager = "org.freedesktop.login1.Manager";
        const bool on = true;
        const bool off = false;

        int delay = AnswerInhibit(desktop);
        Check(delay >= 0 && WaitFor([&] { return !monitor.Poll() && monitor.HoldsSuspendDelay(); }),
              "suspend is delayed until the vault is locked");

        Emit(desktop, login, manager, "PrepareForSleep", &on);
        Check(next() == LockReason::Suspend, "suspend asks for a lock");
        Check(!DelayReleased(delay), "suspend still waits while the vault is being locked");
        monitor.AllowSuspend();
        Check(DelayReleased(delay) && !monitor.HoldsSuspendDelay(),
              "suspend continues after the lock");
        close(delay);

        Emit(desktop, login, manager, "PrepareForSleep", &off);
        std::optional<LockReason> unexpected;
        std::thread poller([&] {
            WaitFor([&] {
                if (const auto reason = monitor.Poll()) unexpected = reason;
                return monitor.HoldsSuspendDelay();
            });
        });
        delay = AnswerInhibit(desktop);
        poller.join();
        Check(!unexpected && delay >= 0 && monitor.HoldsSuspendDelay(),
              "the delay is requested again after resuming");
        monitor.AllowSuspend();
        Check(monitor.HoldsSuspendDelay(), "the delay is kept when no suspend is pending");

        Emit(desktop, "/org/freedesktop/login1/session/_31", "org.freedesktop.login1.Session",
             "Lock", nullptr);
        Check(next() == LockReason::ScreenLock, "session lock request asks for a lock");
        for (const char* interface : {"org.freedesktop.ScreenSaver", "org.gnome.ScreenSaver",
                                      "org.cinnamon.ScreenSaver"}) {
            Emit(desktop, "/ScreenSaver", interface, "ActiveChanged", &on);
            Check(next() == LockReason::ScreenLock, std::string("screen lock: ") + interface);
        }

        // Ignored signals, followed by a real one that must be the next result.
        Emit(desktop, "/ScreenSaver", "org.freedesktop.ScreenSaver", "ActiveChanged", &off);
        Emit(desktop, "/ScreenSaver", "org.freedesktop.ScreenSaver", "ActiveChanged", nullptr);
        Emit(desktop, "/Other", "org.example.Window", "ActiveChanged", &on);
        Emit(desktop, login, manager, "PrepareForSleep", &on);
        Check(next() == LockReason::Suspend, "unlock, malformed and unrelated signals are ignored");
        close(delay);
    }

    setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent/bus", 1);
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/bus", 1);
    {
        SystemLockMonitor offline;
        Check(!offline.Poll() && !offline.HoldsSuspendDelay(), "works without any bus");
        offline.AllowSuspend();
    }

    dbus_connection_close(desktop);
    dbus_connection_unref(desktop);
    dbus_shutdown();
    std::cout << (failures == 0 ? "All monitor tests passed" : "Some tests FAILED") << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
