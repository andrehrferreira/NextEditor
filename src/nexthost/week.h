#pragma once
#include <cstdint>
#include <ctime>

namespace next {

inline std::tm LocalOf(int64_t time) {
    std::tm local = {};
#ifdef _WIN32
    _localtime64_s(&local, &time);
#else
    const std::time_t raw = static_cast<std::time_t>(time);
    localtime_r(&raw, &local);
#endif
    return local;
}

/// Midnight of this PC, `days` before this one. Not 24 hours for each, because a day can have 23 or 25.
inline int64_t MidnightBefore(int64_t now, int days) {
    std::tm day = LocalOf(now);
    day.tm_mday -= days, day.tm_hour = day.tm_min = day.tm_sec = 0, day.tm_isdst = -1;
#ifdef _WIN32
    return _mktime64(&day);
#else
    return static_cast<int64_t>(std::mktime(&day));
#endif
}

/// The midnight with which the week of `now` began, on a Monday.
inline int64_t WeekOf(int64_t now) { return MidnightBefore(now, (LocalOf(now).tm_wday + 6) % 7); }

} // namespace next
