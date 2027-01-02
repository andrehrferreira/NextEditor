#pragma once
#include "platform/log_level.h"
#include "remote/parameters.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;
class Conversation;

/// What an operation knows about the request. One that has to wait returns nothing, and is called again in the next frame.
struct RemoteCall {
    Json parameters;
    /// Who asks, for the log.
    std::string client;
    /// Its process, 0 when it is not known.
    unsigned long process = 0;
    /// Id of the conversation whose own server asks, empty for anybody else.
    std::string conversation;
    /// Frames and seconds since the first call.
    int frames = 0;
    double seconds = 0;
    /// Notes of the operation between two calls.
    Json notes = Json::object();
    /// Runs once when the request ends, also when it fails.
    std::function<void(App&)> cleanup;
    /// Gives what another part of the editor prepares, null while it is not ready.
    std::function<Json()> take;

    bool Has(const char* name) const { return parameters.contains(name) && !parameters[name].is_null(); }
    template <typename T>
    T Get(const char* name, T standard) const {
        return Has(name) ? parameters[name].get<T>() : standard;
    }
};

enum class RemoteEffect {
    /// Only looks.
    Reads,
    /// Changes files or the editor. Waits while the hand of the person holds something.
    Changes,
    /// Needs the window for itself, so only one of them runs at a time.
    UsesWindow,
};

/// One thing that scripts and agents can ask for, declared once: the channel checks the parameters with it, and the
/// tools of the agents are made from it. What goes wrong is thrown as std::runtime_error, with a text that says what to do.
struct RemoteOperation {
    const char* name;
    /// For an agent that never saw the editor.
    const char* help;
    /// Properties of the parameters in the form of JSON Schema.
    const char* parameters;
    std::vector<std::string> required;
    RemoteEffect effect;
    std::function<std::optional<Json>(App&, RemoteCall&)> run;
    /// Only for the programs of the editor, so it is not in the list for the others.
    bool isInternal = false;
};

const std::vector<RemoteOperation>& RemoteOperations();
/// The same list for the programs outside: name, description, schema of the input, and if it only reads.
Json DescribeOperations();
/// Throws when a parameter is unknown, missing or of another type.
inline void CheckParameters(const RemoteOperation& operation, const Json& parameters) { CheckParameters(operation.name, operation.parameters, operation.required, parameters); }

// ─── The groups of the list ─────────────────────────────────────────────────

std::vector<RemoteOperation> EditorOperations();
std::vector<RemoteOperation> DocumentOperations();
std::vector<RemoteOperation> SettingOperations();
std::vector<RemoteOperation> WindowOperations();
std::vector<RemoteOperation> MessageOperations();
std::vector<RemoteOperation> HostOperations();
std::vector<RemoteOperation> PhoneOperations();
std::vector<RemoteOperation> BotOperations();
std::vector<RemoteOperation> PushOperations();
std::vector<RemoteOperation> ReportOperations();
std::vector<RemoteOperation> BoardOperations();
std::vector<RemoteOperation> StepsOperations();
std::vector<RemoteOperation> WorkOperations();
std::vector<RemoteOperation> AgentOperations();
std::vector<RemoteOperation> ServerOperations();

// ─── Shared by them ─────────────────────────────────────────────────────────

/// The conversation of this window whose tool is at work with these parameters, also in one of its agents. Null for none.
Conversation* AskerOf(App& app, std::string_view tool, const Json& parameters);
/// Messages of the log from this number on, each one in a line of text.
Json MessagesSince(const App& app, long long number, LogLevel lowest, size_t limit);
/// Letters and digits in lower case, so that "text_size" finds "Text size".
std::string Plain(std::string_view name);

} // namespace next
