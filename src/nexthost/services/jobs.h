#pragma once
#include "nexthost/services/ceiling.h"
#include "nexthost/services/choices.h"
#include "nexthost/services/service.h"
#include "platform/json_text.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next::services {

/// What a session asked for, until its files are there.
struct Job {
    std::string id = {};
    std::shared_ptr<const Work> work = {};
    /// The files of the project behind its pictures or its texts, to read them again after the end of the host.
    std::vector<std::string> from = {};
    int count = 1;
    /// Runs of the script of the person that ended, of `count`. One can give several files.
    int made = 0;
    /// Folder of the project, and the first file from there.
    std::filesystem::path project = {};
    std::string to = {};
    std::string session = {};
    /// The service that was asked for by name. No other one is used then.
    std::string asked = {};
    /// A program of the developer asked, which waits itself for the answer. So no session hears of it, and nothing of it is on the disk.
    bool isOfProgram = false;

    enum class State { Working, Done, Failed } state = State::Working;
    /// The service that makes it now, or that made it.
    std::string service = {};
    /// From the folder of the project.
    std::vector<std::string> files = {};
    /// What the session tells the person, such as why it was not the first service.
    std::string note = {};
    /// How far it is, when that is known. Only in memory.
    std::string progress = {};
    std::string problem = {};
    /// As the service tells it.
    std::string cost = {};
    /// The answer to a question, as in Outcome, and the model that gave it. Only in memory.
    std::string text = {}, model = {};
    int64_t tokensIn = 0, tokensOut = 0;
    bool isCut = false;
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
    /// What the person is asked before it goes on, while they did not answer.
    struct Question {
        std::string id, why;
        /// Without an answer until then it is a no. In steady seconds, and as time of the clock for the person.
        double endsAt = 0;
        int64_t until = 0;
    };
    std::optional<Question> question = {};
    /// The services that the person said yes to, for this job.
    std::vector<std::string> allowed = {};
    /// It went out to a service, so it may have cost something.
    bool wasSent = false;
    /// What it took by now at its services: things, tokens or decisions, and the most of it where nobody knows. Only with a Ceiling.
    double used = 0;
    /// What it holds of the limit of the week at its service, and if something may have been made there by now.
    Ceiling::Held held = {};
    bool mayBeMade = false;
    /// The host of before fell while a service made it, so its next files may be in the project already.
    bool wasCut = false;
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
        /// The texts of the project that go with a question. Throws as well.
        std::function<std::vector<Work::File>(const Job& job)> texts;
        /// Writes a file of the project that is not there yet, and gives its name from there. Throws when it cannot.
        std::function<std::string(const Job& job, const std::string& bytes)> save;
        /// The script of the person, or what the team lends, in the place of `send`. None of them waits for it. Why it cannot make this,
        /// its begin and a look.
        std::function<std::string(const Service& service, const Job& job)> whyNot = {};
        std::function<Outcome(const Job& job)> begin = {}, look = {};
        /// Tells whoever listens: the kind of the event, a text for the person and the job, null for a service.
        std::function<void(const char* kind, const std::string& text, const Service& service, const Job* job)> tell = {};
        /// Counts what goes out, except for a script of this PC or of the team. Without one nothing is counted.
        const Ceiling* ceiling = nullptr;
        /// The person said yes before, with a limit, so they are asked about none of them.
        bool asksNobody = false;
    };

    Jobs(const ServiceList& services, Choices& choices, Outside outside) : m_services(services), m_choices(choices), m_outside(std::move(outside)) {}

    /// Throws when no service can do it, with the reason of each.
    Job& Add(Job job);
    void Update();
    /// The jobs for a file, with what it takes to go on with them.
    Json Kept() const;
    /// Goes on with the jobs of a host that ended, from what Kept gave. What was being asked for at that moment may have been made and
    /// paid, so it fails and is not asked for again. One of the script of the person stays there, and never goes to a service that costs.
    void Resume(const Json& kept);
    const Job* Find(std::string_view id) const;

    enum class Reply { No, Once, Today };
    /// The answer of the person to the question with this id. Today: yes to this one and to others of the project, `most` things in
    /// all until midnight, from the same service. That is only in memory, so another host asks again. Throws when the question is
    /// not there any more.
    void Answer(std::string_view question, Reply reply, int most);
    /// Nobody wants it any more. What a service has already goes on, because it is paid by then.
    void Drop(std::string_view id, const std::string& why);
    /// What it makes, such as "3 pictures".
    static std::string ThingsOf(const Job& job);
    /// What it costs at the service that it is at, and what the last one cost there. Empty when neither is known.
    std::string PriceOf(const Job& job) const;
    /// The newest last.
    const std::vector<std::unique_ptr<Job>>& All() const { return m_jobs; }
    bool IsBusy() const;

private:
    /// Goes to the first service that was not asked yet and can do it. Fails the job when there is none.
    void GoOn(Job& job);
    void Send(Job& job);
    /// Why the person has to be asked before this job goes to its service, empty when they do not have to.
    std::string WhyAsk(const Job& job) const;
    /// Asks the person when that has to be, and takes the end of the time as a no. True while the job may not go on.
    bool WaitsForPerson(Job& job);
    /// The job goes on without the service that the person did not want.
    void Deny(Job& job, const std::string& why);
    /// The work as this service gets it, with its model and the names of the pictures there.
    Work WorkFor(const Job& job, const Service& service) const;
    void Take(Job& job, Outcome outcome);
    void Keep(Job& job, const Outcome& outcome);
    /// The service has no credit, or did not take its key: marks it and tells the person once.
    void MarkIt(const Service& service, const Outcome& outcome);
    /// Goes to the next service after this one.
    void Leave(Job& job, const Service& service, const std::string& why);
    void Fail(Job& job, const std::string& problem);
    void Again(Job& job, double seconds);
    /// If this service can be asked for this work now. The reason, when it cannot.
    std::string WhyNot(const Job& job, const Service& service) const;
    /// Why the limit of the week keeps this job from the service, empty when it does not.
    std::string WhyOver(const Job& job, const Service& service) const;
    /// Counts what the job took at its service in the place of the most that it held.
    void Settle(Job& job, const Outcome* done = nullptr);

    const ServiceList& m_services;
    Choices& m_choices;
    Outside m_outside;
    std::vector<std::unique_ptr<Job>> m_jobs;
    /// What the person allowed for today: how many things are left, for a project, a service and a kind of work.
    struct Allowance {
        std::filesystem::path project;
        std::string service;
        Kind kind;
        int left = 0;
        int64_t until = 0;
    };
    Allowance* AllowanceOf(const Job& job);
    std::vector<Allowance> m_allowances;
};

} // namespace next::services
