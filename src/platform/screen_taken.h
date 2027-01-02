#pragma once
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace next {

/// Windows says it for a game, a film and a talk with slides.
inline bool IsScreenTaken() {
#ifdef _WIN32
    QUERY_USER_NOTIFICATION_STATE state{};
    return SUCCEEDED(SHQueryUserNotificationState(&state)) && (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE);
#else
    return false;
#endif
}

} // namespace next
