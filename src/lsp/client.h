#pragma once
#include "platform/json_text.h"
#include "platform/piped_program.h"
#include <chrono>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// What a language server says about a file, with lines from 0 and the units of UTF-16 of the protocol.
struct ServerProblem {
    int line = 0;
    int from = 0;
    int endLine = 0;
    int end = 0;
    /// 1 error, 2 warning, 3 information, 4 hint.
    int severity = 1;
    std::string text;
    std::string source;
};
struct ServerProblems {
    /// As FileKeyOf.
    std::string file;
    /// Of the text that it looked at, when it says so.
    std::optional<int> version;
    std::vector<ServerProblem> problems;
};

/// One language server and the talk with it. It knows nothing of the window: who holds it calls Update when `wake` was called and
/// after WaitTime. Reading, writing and all JSON of size are in other threads.
class LanguageClient {
public:
    enum class Stage { Starting, Ready, Stopping, Ended };
    using Clock = std::chrono::steady_clock;
    using Answer = std::expected<Json, std::string>;
    struct Limits {
        std::chrono::milliseconds start{60000};
        std::chrono::milliseconds stop{3000};
        std::chrono::milliseconds flood{10000};
        int messagesInFlood = 50000;
    };
    struct Setup {
        /// Looks for the program, in another thread.
        std::function<PipedProgram::Launch()> find;
        std::filesystem::path root;
        /// There is something for Update. From other threads.
        std::function<void()> wake;
        Limits limits{};
    };

    explicit LanguageClient(Setup setup);
    ~LanguageClient();
    LanguageClient(const LanguageClient&) = delete;
    LanguageClient& operator=(const LanguageClient&) = delete;

    /// Takes what came, calls who asked, and ends what took too long.
    void Update();
    /// The time until Update has something to do although nothing comes.
    std::optional<Clock::duration> WaitTime() const;

    Stage GetStage() const { return m_stage; }
    /// Why it is Ended: its own last words, or what it did wrong. Empty after Stop.
    const std::string& Reason() const { return m_reason; }
    /// What it can do, from its answer to `initialize`.
    const Json& Capabilities() const { return m_capabilities; }
    unsigned long ProcessId() const;
    /// About how many bytes it did not read yet.
    std::size_t Unsent() const;

    /// The files that the person has open. What comes before the server is ready waits, and goes as the last text.
    void Open(const std::filesystem::path& file, const std::string& language, std::string text);
    /// Returns the version of the text, which problems and answers name. 0 for a file that is not open.
    int Change(const std::filesystem::path& file, std::string text);
    void Save(const std::filesystem::path& file, std::string text);
    void Close(const std::filesystem::path& file);

    /// Asks when it is ready, and returns the number of the question. 0 when it is not, and `then` is never called.
    /// `then` gets the answer or why there is none, once, in Update. After `patience` the question is taken back.
    int Ask(const std::string& method, Json params, std::function<void(Answer)> then, std::chrono::milliseconds patience);
    /// Takes a question back. Its `then` is not called any more, also when the answer still comes.
    void Cancel(int question);

    /// The last problems of each file that has new ones.
    std::vector<ServerProblems> TakeProblems();
    /// Errors and warnings that it wants to show to the person.
    std::vector<std::string> TakeMessages();

    /// Says goodbye, and ends the server when it does not go. It goes on in Update until the stage is Ended.
    void Stop();

private:
    struct Shared;
    struct Question {
        std::function<void(Answer)> then;
        Clock::time_point until;
    };
    struct File {
        std::string address;
        std::string language;
        int version = 1;
        /// Only until the server is ready.
        std::string text;
    };

    int Put(const std::string& method, Json params, std::function<void(Answer)> then, std::chrono::milliseconds patience);
    void Tell(const std::string& method, Json params);
    void Greet(const std::filesystem::path& root);
    void BeReady(const Json& answer);
    void SendOpen(const File& file, std::string text);
    void EndAs(const std::string& reason);
    void GiveUp(const std::string& reason);

    std::shared_ptr<Shared> m_shared;
    Limits m_limits;
    Stage m_stage = Stage::Starting;
    std::string m_reason;
    Json m_capabilities;
    std::map<int, Question> m_questions;
    int m_lastQuestion = 0;
    /// By FileKeyOf.
    std::map<std::string, File> m_files;
    /// When a server that was told to stop is ended.
    Clock::time_point m_stopsAt;
    bool m_hearsFiles = false;
    bool m_hearsChanges = false;
    bool m_hearsSaves = false;
    bool m_wantsTextOfSave = false;
};

} // namespace next
