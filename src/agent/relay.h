#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace next {

/// How a message from the window of another project begins. The name of the project comes after it.
inline constexpr const char* kFromWindow = "Another Claude session sent this, from the window of the project ";

/// What Claude gets from another window: a line of the editor, and the text between two tags. The text and the name come from
/// outside, so neither can end the frame, open another one or speak as the editor. Its beginning tells the timeline, also in the
/// file, that the person did not write it.
std::string RelayText(const std::string& from, const std::string& text);
/// The text as the other window sent it, for people. Also of a message from before its lines had a mark. What is not such a
/// message comes back as it is.
std::string SentText(const std::string& relayed);
/// A name that comes from outside, such as that of a project, as one short line without quotes and tags.
std::string NameFromOutside(const std::string& name, size_t longest = 80);
/// Bytes of the name of a file, which can have a long path.
inline constexpr size_t kLongestPlace = 400;

/// How the record begins that an agent gets of what was said before with another one.
inline constexpr const char* kHandoffStart = "[Conversation handoff from ";
/// How the text that is selected in the editor begins for Claude.
inline constexpr const char* kContextStart = "<editor_context ";
/// The place of a selection and its text, in a frame that neither of them can end, as that of a message from another window.
std::string ContextText(const std::string& name, const std::string& text);
/// The name and the text of such a frame, for people. Also of one from before its lines had a mark. Nothing when it is broken.
std::optional<std::pair<std::string, std::string>> ReadContext(const std::string& context);
/// The text with one more \ in each tag of a frame, for where it goes without a frame of its own.
std::string WithoutFrames(const std::string& text);

} // namespace next
