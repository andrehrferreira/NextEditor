#pragma once
#include "nexthost/services/choices.h"
#include "nexthost/services/service.h"
#include "platform/json_text.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace next::services {

/// What a session asked for, until its files are there.
struct Job {
    std::string id = {};
    std::shared_ptr<const Work> work = {};
    /// The files of the project behind its pictures, to read them again after the end of the host.
    std::vector<std::string> from = {};
    int count = 1;
    /// Folder of the project, and the first file from there.
    std::filesystem::path project = {};
    std::string to = {};
    std::string session = {};
    /// The service that was asked for by name. No other one is used then.
    std::string asked = {};

    enum class State { Working, Done, Failed } state = State::Working;
    /// The service that makes it now, or that made it.
    std::string service = {};
    /// From the folder of the project.
    std::vector<std::string> files = {};
    /// What the session tells the person, such as why it was not the first service.
    std::string note = {};
    std::string problem = {};
    /// As the service tells it.
    std::string cost = {};
    int64_t began = 0;
    int64_t ended = 0;

    // ─── Of the runner ───────────────────────────────────────────────────
    enum class Step { Upload, Begin, Look } step = Step::Begin;
    bool isSending = false;
    /// When to go on, in steady seconds.
    double at = 0;
    std::string handle = {};
    /// The names that its pictures got at the service, for one that takes them before the work.
    std::vector<std::string> uploaded = {};
    /// Times that this service was asked again: at the limit of the moment, without an answer, and while it works.
    int slow = 0, broken = 0, silent = 0;
    double waited = 0;
    /// A service that did not make it, and why, in words for the person.
    struct Left {
        std::string service, why;
    };
    std::vector<Left> left = {};
};

/// Makes the jobs: asks the first service that can, reads what its answer means, waits, asks again or goes to the next one. It
/// knows no network, so a test gives it the answers.
class Jobs {
public:
    struct Outside {
        /// Seconds that only go forward, and the time of the clock.
        std::function<double()> steady;
        std::function<int64_t()> now;
        std::function<bool(const Service&)> hasKey;
        /// Sends the request of a service and calls `done` in an Update of the host, with what the answer means. Results that are only
        /// an address are bytes by then.
        std::function<void(const Service& service, WebRequest request, std::function<void(Outcome)> done)> send;
        /// Writes what Kept gives, before anything goes out.
        std::function<void()> keep;
        /// A picture of the project to start from. Throws when it is not there any more.
        std::function<Work::Picture(const Job& job, const std::string& from)> picture;
        /// Writes a file of the project that is not there yet, and gives its name from there. Throws when it cannot.
        std::function<std::string(const Job& job, const std::string& bytes)> save;
        /// Tells whoever listens: the kind of the event, a text for the person and the job, null for a service.
        std::function<void(const char* kind, const std::string& text, const Service& service, const Job* job)> tell;
    };

    Jobs(const std::vector<Service>& services, Choices& choices, Outside outside) : m_services(services), m_choices(choices), m_outside(std::move(outside)) {}

    /// Throws when no service can do it, with the reason of each.
    Job& Add(Job job);
    void Update();
    /// The jobs for a file, with what it takes to go on with them.
    Json Kept() const;
    /// Goes on with the jobs of a host that ended, from what Kept gave. What was being asked for at that moment may have been made and
    /// paid, so it fails and is not asked for again.
    void Resume(const Json& kept);
    const Job* Find(std::string_view id) const;
    /// The newest last.
    const std::vector<std::unique_ptr<Job>>& All() const { return m_jobs; }
    bool IsBusy() const;

private:
    /// Goes to the first service that was not asked yet and can do it. Fails the job when there is none.
    void GoOn(Job& job);
    void Send(Job& job);
    /// The work as this service gets it, with its model and the names of the pictures there.
    Work WorkFor(const Job& job, const Service& service) const;
    void Take(Job& job, Outcome outcome);
    void Keep(Job& job, const Outcome& outcome);
    /// The service has no credit, or did not take its key: marks it and tells the person once.
    void MarkIt(const Service& service, const Outcome& outcome);
    /// Goes to the next service after this one.
    void Leave(Job& job, const Service& service, std::string why);
    void Fail(Job& job, const std::string& problem);
    void Again(Job& job, double seconds);
    /// If this service can be asked for this work now. The reason, when it cannot.
    std::string WhyNot(const Job& job, const Service& service) const;

    const std::vector<Service>& m_services;
    Choices& m_choices;
    Outside m_outside;
    std::vector<std::unique_ptr<Job>> m_jobs;
};

} // namespace next::services
