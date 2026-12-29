#include "browser/browser.h"
#include "app/app.h"

namespace next::browser {

/// There is no nextbrowser on Linux yet, which is the program between Chrome and the agents.
bool IsConnected() { return false; }
void Connect(App& app) { app.Notify(LogLevel::Info, "Browser", "Chrome cannot be connected on Linux yet"); }
void Refresh(const App&) {}

} // namespace next::browser
