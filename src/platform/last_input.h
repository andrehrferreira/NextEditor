#pragma once
#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#endif

namespace next {

/// Since the last input of the person, in any program. When the OS does not say it, they count as there.
inline double SecondsOfRest() {
#ifdef _WIN32
    LASTINPUTINFO last{sizeof last, 0};
    if (!GetLastInputInfo(&last)) return 0;
    const DWORD rest = GetTickCount() - last.dwTime; // right also when the count of Windows began again at 0
    return rest / 1e3;
#else
    static std::mutex mutex;
    static auto lastQueried = std::chrono::steady_clock::time_point{};
    static double lastSeconds = 0.0;
    const std::scoped_lock lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    if (lastQueried.time_since_epoch().count() != 0 && now - lastQueried < std::chrono::seconds(2)) {
        return lastSeconds;
    }
    lastQueried = now;
    FILE* pipe = ::popen("gdbus call --session --dest org.gnome.Mutter.IdleMonitor --object-path /org/gnome/Mutter/IdleMonitor/Core --method org.gnome.Mutter.IdleMonitor.GetIdletime 2>/dev/null", "r");
    if (pipe) {
        char buf[128] = {};
        if (std::fgets(buf, sizeof(buf), pipe)) {
            const char* p = buf;
            while (*p && (*p < '0' || *p > '9')) ++p;
            if (*p) {
                const unsigned long long ms = std::strtoull(p, nullptr, 10);
                lastSeconds = static_cast<double>(ms) / 1000.0;
            }
        }
        ::pclose(pipe);
    }
    return lastSeconds;
#endif
}

} // namespace next
