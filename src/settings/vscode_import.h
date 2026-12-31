#pragma once
#include <string>
#include <string_view>

namespace next {

class App;

/// Reads the settings of VS Code of this user of Windows and gives their equivalents to the settings of the user here. Its
/// colour theme becomes a mod of the user, which Plugins turns off. A notice says what came, and the output what has no
/// equivalent.
void ImportFromVsCode(App& app);

/// The equivalents here of some settings of VS Code, both as JSON. What they do not name is left out.
std::string SettingsFromVsCode(std::string_view settings);
/// The text without the comments, and without a comma right before } or ], as VS Code writes its files.
std::string WithoutComments(std::string_view text);

} // namespace next
