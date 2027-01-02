#pragma once
#include "pulls/forge_program.h"
#include "remote/operations.h"
#include "remote/parameters.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

/// What a part of the host has to have, and what the host gives to it. See docs/specs/nexthost.md.
namespace next {

class HostBase;

/// Who asks. The host takes it from Windows, and not from what the message says.
enum class HostRole : unsigned { Window = 1, Bar = 2, Assistant = 4, Agent = 8 };
/// Some of them together.
using HostRoles = unsigned;
constexpr HostRoles operator|(HostRole one, HostRole other) { return static_cast<HostRoles>(one) | static_cast<HostRoles>(other); }
constexpr HostRoles operator|(HostRoles some, HostRole other) { return some | static_cast<HostRoles>(other); }
constexpr bool Has(HostRoles roles, HostRole role) { return (roles & static_cast<HostRoles>(role)) != 0; }
/// What the person holds: it can bring their words, and answer for them.
inline constexpr HostRoles kPersonRoles = HostRole::Window | HostRole::Bar;
inline constexpr HostRoles kAllRoles = kPersonRoles | HostRole::Assistant | HostRole::Agent;
/// "window", "bar", "assistant" or "agent".
const char* NameOf(HostRole role);

// ─── What happened ──────────────────────────────────────────────────────────

struct HostEvent {
    /// Such as "turn.ended". The list is in the spec.
    std::string kind;
    std::string folder = {};
    std::string project = {};
    std::string session = {};
    std::string title = {};
    std::string text = {};
    /// Members of this kind alone, such as the id of a job.
    Json more = Json::object();
    /// Given by the host.
    long long number = 0;
    int64_t time = 0;
};

// ─── The windows ────────────────────────────────────────────────────────────

struct HostQuestion {
    std::string id;
    /// "permission", "plan" or "choice".
    std::string kind;
    std::string title;
    std::string detail;
    std::vector<std::string> choices;
    bool isRisky = false;
};

struct HostConversation {
    std::string session;
    std::string title;
    std::string account;
    std::string model;
    /// Those of docs/specs/messages-between-windows.md.
    std::string state;
    /// The one that the person has in front in its window.
    bool isActive = false;
    /// Start of its last answer.
    std::string answer;
    std::optional<HostQuestion> question;
    /// When it began to work, in seconds since 1970, also over a question. 0 while it does not.
    int64_t turnSince = 0;
};

/// A login of Claude Code that a window knows. Only its name and its folder: what is in the folder belongs to that program.
struct HostAccount {
    std::string name;
    /// Empty is the one that Claude Code uses by itself.
    std::string folder;
    /// The one of the project of that window.
    bool isUsed = false;
    /// Why the talk of the assistant may not use it now, for the person: it reached the part of the week that they allow. Empty when it may.
    std::string held = {};
};

/// A window as it last reported.
struct HostWindow {
    unsigned long process = 0;
    std::string build = {};
    std::string folder = {};
    std::string project = {};
    std::vector<HostConversation> conversations = {};
    /// Not in `report`, which every agent can read.
    std::vector<HostAccount> accounts = {};
    /// When the person last had it in front, by SteadySeconds. 0 is never.
    double frontAt = 0;
    /// The rest of what it said, also what is not above.
    Json report = Json::object();
};

// ─── The operations ─────────────────────────────────────────────────────────

/// What an operation knows about the request. One that has to wait returns nothing, and is called again when something
/// happens, and at least once a second.
struct HostCall {
    Json parameters;
    HostRole role = HostRole::Agent;
    unsigned long process = 0;
    /// What the program says of itself. Only for counting and for the screen: it gives no right.
    std::string client;
    struct From {
        std::string folder;
        std::string session;
    } from;
    /// Since the first call.
    double seconds = 0;
    /// Notes of the operation between two calls.
    Json notes = Json::object();
    /// Runs once when the request ends, also when it fails.
    std::function<void(HostBase&)> cleanup;
    /// Gives what another thread prepares, null while it is not ready. See InBackground.
    std::function<Json()> take;

    bool Has(const char* name) const { return parameters.contains(name) && !parameters[name].is_null(); }
    template <typename T>
    T Get(const char* name, T standard) const {
        return Has(name) ? parameters[name].get<T>() : standard;
    }
};

/// RemoteOperation, with a HostCall in the place of the App. What goes wrong is thrown as std::runtime_error, with a text that
/// says what to do.
struct HostOperation {
    const char* name;
    /// For an agent that never saw the host.
    const char* help;
    /// Properties of the parameters in the form of JSON Schema.
    const char* parameters;
    std::vector<std::string> required;
    /// Reads goes on while the host is about to be replaced, and the others are refused then.
    RemoteEffect effect;
    /// Who may ask for it. The others get an error.
    HostRoles roles;
    std::function<std::optional<Json>(HostBase&, HostCall&)> run;
    /// For the programs of the editor, so `describe` does not give it as a tool.
    bool isInternal = false;
};

// ─── The host and its parts ─────────────────────────────────────────────────

/// The program that connects this computer with the others of a team, and in a check where its relay is.
struct TeamPrograms {
    /// Empty when there is none. A script in Python stands for it in a check.
    std::filesystem::path link;
    std::string relay;
    /// How many seconds nobody may have changed a file of a shared project before it counts.
    double rest = 10;
    /// In a check: what stands for the Recycle Bin, how many bytes the disk has, and the step of a download at which the host ends.
    std::filesystem::path bin = {};
    std::optional<uint64_t> room = {};
    std::string diesAt = {};
    /// In a check: a file with the seconds since the last input of the person.
    std::filesystem::path input = {};
};

/// The program of the voice of the assistant, and its library and models.
struct VoicePrograms {
    /// Empty when there is none. A script in Python stands for it in a check.
    std::filesystem::path program;
    std::filesystem::path files = {};
    /// In a check: the language of its voice, such as "pt", and a file that is there while another program has the whole screen.
    std::string language = {};
    std::filesystem::path screen = {};
    /// In a check: the table of the files to download, in the place of the one in voice_table.cpp, and how many bytes the disk has.
    bool isCheck = false;
    std::filesystem::path table = {};
    std::optional<uint64_t> room = {};
    /// In a check: a WAV file that the microphone hears. What the program says goes beside it, and not to the loudspeakers.
    std::filesystem::path sound = {};
};

/// What the host gives to a part.
class HostBase {
public:
    virtual ~HostBase() = default;
    virtual void Publish(HostEvent event) = 0;
    /// The windows as they last reported.
    virtual const std::vector<HostWindow>& Windows() const = 0;
    /// Asks a window on another thread. `reply` runs in an Update, with an empty `problem` when it worked.
    virtual void AskWindow(unsigned long process, std::string method, Json parameters, std::function<void(Json answer, std::string problem)> reply) = 0;
    /// A program that a part started. It, and what it starts, has this role until it ends.
    virtual void Trust(unsigned long process, HostRole role) = 0;
    /// Folder of the files of this part.
    virtual std::filesystem::path Store(std::string_view part) const = 0;
    /// The editor that this host belongs to, to start its bar. The files that come with it are in the same folder.
    virtual std::filesystem::path Editor() const = 0;
    /// Arguments for a program of the editor that a part starts for this host: the store, the values given with --set, and in a
    /// check that nobody sees it and with whom it ends.
    virtual std::vector<std::string> EditorArguments() const = 0;
    /// This is the host of a check, so nothing that it starts shows itself or uses what the person has.
    virtual bool IsHidden() const = 0;
    /// Claude Code of this computer, or in a check only the one that the check gave. Empty when there is none.
    virtual std::filesystem::path Claude() const = 0;
    /// The gh of the person, with their login, or in a check only the script that the check gave.
    virtual ForgePrograms Forge() const = 0;
    /// The program of the network of a team, or in a check only what the check gave.
    virtual TeamPrograms Team() const = 0;
    /// The program of the voice, or in a check only what the check gave.
    virtual VoicePrograms Voice() const = 0;
    /// A game, a film or a talk with slides has the whole screen.
    virtual bool IsScreenTaken() const = 0;
    /// A switch gives 0 or 1. A name that is not in settings/editor-default.json throws.
    virtual double Setting(std::string_view name) const = 0;
    virtual std::string SettingText(std::string_view name) const = 0;
    /// Never with a parameter of a request, so never with a key, a prompt or a word of the person.
    virtual void Log(LogLevel level, std::string_view part, const std::string& text) = 0;
    /// Wakes the thread of the host. Any thread can call it.
    virtual void Wake() = 0;
};

/// What a part gives to the host. All of it runs on the thread of the host and never waits.
class HostPart {
public:
    virtual ~HostPart() = default;
    virtual std::vector<HostOperation> Operations() = 0;
    virtual void Open(HostBase& host) = 0;
    /// Called when something arrived, and at least once a second.
    virtual void Update(HostBase& host) = 0;
    virtual void TakeEvent(HostBase&, const HostEvent&) {}
    /// The host waits for this before it lets itself be replaced or ends.
    virtual bool IsBusy() const { return false; }
    /// The host stays for this and starts with Windows, and lets itself be replaced all the same.
    virtual bool IsNeeded() const { return false; }
    /// Adds members to the answer of `status`, such as "jobs".
    virtual void Describe(Json&) const {}
    /// The host ends now. Its files have to be whole after this.
    virtual void Close(HostBase&) {}
};

/// Puts a part in the host. One line in a .cpp of the part does it, and no file of the base changes:
///
///     const next::HostPartEntry kEntry("services", [] { return std::make_unique<Services>(); });
///
/// Every .cpp in src/nexthost/ is built into the host.
class HostPartEntry {
public:
    using Make = std::unique_ptr<HostPart> (*)();
    HostPartEntry(const char* name, Make make) : name(name), make(make) { All().push_back(this); }
    static std::vector<const HostPartEntry*>& All() {
        static std::vector<const HostPartEntry*> all;
        return all;
    }

    const char* name;
    Make make;
};

/// Does some work on another thread, for HostCall::take. The function gives null until the result is there, and throws what the
/// work threw. The host wakes up when it is ready. The work must not use anything of the thread of the host.
template <typename Work>
std::function<Json()> InBackground(HostBase& host, Work work) {
    struct Slot {
        std::mutex mutex;
        Json value;
        std::string problem;
    };
    const auto slot = std::make_shared<Slot>();
    std::thread([slot, &host, work = std::move(work)]() mutable {
        Json value;
        std::string problem;
        try {
            value = work();
        } catch (const std::exception& wrong) {
            problem = *wrong.what() ? wrong.what() : "It failed without a reason";
        }
        {
            const std::scoped_lock lock(slot->mutex);
            slot->value = std::move(value), slot->problem = std::move(problem);
        }
        host.Wake();
    }).detach();
    return [slot] {
        const std::scoped_lock lock(slot->mutex);
        if (!slot->problem.empty()) throw std::runtime_error(slot->problem);
        return std::exchange(slot->value, Json());
    };
}

} // namespace next
