#pragma once
#include <imgui.h>
#include <string>
#include <vector>

namespace next {

class App;

/// The newest lines of a history that are there at first.
inline constexpr size_t kFirstLines = 20;
/// Narrower than this a line of the history stands in two.
inline constexpr float kTable = 640;

/// "18:40", with the day when it is not today.
std::string WhenText(int64_t time);
/// How a request ended. `isMine`: it ran on this PC.
std::string EndText(const std::string& end, bool isMine);
/// If this person of the team is who sits here, so that it is about their other PCs.
bool IsMe(const App& app, const std::string& id);

/// What the sections of the page Team about lending draw with.
class LendingParts {
public:
    /// The texts that were drawn last.
    std::vector<std::string> shown;

protected:
    void Line(const std::string& text, ImU32 tint);
    void Heading(const char* text);
    /// A name with a line under it, and a button at the right, or under both when there is no room. If it was pressed.
    bool Row(const std::string& name, const std::string& text, ImU32 tint, const char* image, const char* button, bool isOn = true);
};

} // namespace next
