#pragma once

namespace next {
class App;
}

/// The browser of the person, for the agents. See docs/specs/browser.md.
namespace next::browser {

/// If a bridge runs, which is while Chrome is open and its extension is on.
bool IsConnected();
/// Says that it is connected, or starts the program that asks the person and connects it.
void Connect(App& app);
/// Brings the bridge and the extension of this build to where Chrome has them, when the installed editor was updated.
void Refresh(const App& app);

} // namespace next::browser
