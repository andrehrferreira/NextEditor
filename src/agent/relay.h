#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace next {

/// How a message from the window of another project begins. The name of the project comes after it.
inline constexpr const char* kFromWindow = "Another Claude session sent this, from the window of the project ";
/// The same for a conversation with an agent of another maker, whose name comes after it.
inline constexpr const char* kFromAgent = "A session of another agent, ";
/// The same for the report of an agent of the editor, whose name comes after it, and for what such an agent is told.
inline constexpr const char* kFromOwnAgent = "The report of an agent that you started, ";
inline constexpr const char* kFromParent = "You are an agent of the editor. The conversation that started you says this, ";
/// If a text is a message from the window of another project, or from or to an agent of the editor.
bool IsRelayed(std::string_view text);

/// What Claude gets from another window: a line of the editor, and the text between two tags. The text and the name come from
/// outside, so neither can end the frame, open another one or speak as the editor. Its beginning tells the timeline, also in the
/// file, that the person did not write it. `agent` is the name of the one that sent it, empty for Claude.
std::string RelayText(const std::string& from, const std::string& text, const std::string& agent = "");
/// The same frame between a conversation and an agent of the editor. `start` is one of the two above, `name` is that of who speaks,
/// and `state` is what the editor says about it.
std::string OwnAgentText(const char* start, const std::string& name, const std::string& state, const std::string& text);
/// Of such a frame, which has nothing of a window.
bool IsOfOwnAgent(std::string_view text);
/// The project for people, with the agent when it is not Claude.
std::string SenderName(const std::string& from, const std::string& agent);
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
