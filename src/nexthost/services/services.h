#pragma once
#include "nexthost/part.h"
#include "nexthost/services/choices.h"
#include "nexthost/services/jobs.h"
#include "nexthost/services/keys.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace next::services {

/// The AI services as a part of the host: the keys, the order of the person, and the work that is being made. See
/// docs/specs/ai-services.md.
class Services : public HostPart {
public:
    std::vector<HostOperation> Operations() override;
    void Open(HostBase& host) override;
    void Update(HostBase& host) override;
    bool IsBusy() const override { return m_jobs && m_jobs->IsBusy(); }
    void Describe(Json& status) const override;
    void Close(HostBase& host) override { Write(host); }

private:
    /// What the threads that wait for a service give back.
    struct Arrived {
        std::mutex mutex;
        std::vector<std::function<void()>> all;
    };

    /// The operations of a session.
    std::vector<HostOperation> Tools();
    /// The operations of the page.
    std::vector<HostOperation> OfPage();
    /// Those that bring keys from .env files.
    std::vector<HostOperation> OfImport();
    /// After the key of a service was typed, brought or forgotten, which `how` says for the log.
    void KeyChanged(HostBase& host, const Service& service, const char* how);
    /// The answer to what the person did, which is on the disk by then.
    Json Changed(HostBase& host);
    /// The tool of a kind of work.
    HostOperation Maker(Kind kind, const char* name, const char* description, const char* parameters, std::vector<std::string> required);
    std::optional<Json> Make(HostBase& host, HostCall& call, Kind kind);
    /// The same for a question, whose answer goes to the session.
    std::optional<Json> AskFor(HostBase& host, HostCall& call, Kind kind);
    std::optional<Json> WaitForJob(HostCall& call) const;
    /// Throws when too many jobs are being made.
    void CheckRoom() const;
    /// The jobs of a project, with those that ended a short time ago.
    Json JobsOf(const std::string& folder) const;
    Json Standings() const;
    /// All that the page shows. Never a key.
    Json Board() const;
    /// What the person is asked now, for every window. The words are of the editor: of the model there is only the name of the file.
    Json Questions() const;
    /// The service of a request, which throws when there is none.
    const Service& Named(const HostCall& call) const;

    /// A host that nobody sees has only the services that its check stands for, on this computer.
    void TakeStandIns(const std::filesystem::path& file);
    void Send(HostBase& host, const Service& service, WebRequest request, std::function<void(Outcome)> done);
    /// Takes the keys that a window wrote by itself, such as the one of OpenRouter for its conversations.
    void LookAtKeys(HostBase& host);
    /// Does `work` on a thread of its own, with the keys of the service, and what it returns in an Update.
    void Run(HostBase& host, const Service& service, std::function<std::function<void()>(const WebKeys&)> work);
    /// Asks the services what is left, while somebody looks at the page and not more often than it changes.
    void LookAtCredits(HostBase& host);
    void TakeCredit(HostBase& host, const Service& service, const std::optional<Credit>& credit, double askedAt);
    void Tell(HostBase& host, const char* kind, const std::string& text, const Service& service, const Job* job) const;
    void Write(HostBase& host);
    /// Goes on with the jobs of the host before this one.
    void Resume(HostBase& host);

    std::vector<Service> m_services = KnownServices();
    Choices m_choices;
    KeyBook m_keys;
    /// When the file of the keys was looked at, in steady seconds, and what was wrong with it then.
    double m_lookedAt = 0;
    std::string m_keysProblem;
    std::unique_ptr<Jobs> m_jobs;
    /// What services/jobs.json has.
    std::string m_kept;
    /// What is left at each service, as it said last.
    struct Left {
        std::optional<Credit> credit;
        /// In steady seconds. 0 asks again.
        double askedAt = 0;
        bool isAsking = false;
    };
    std::map<std::string, Left> m_left;
    /// Until when the page counts as looked at, in steady seconds.
    double m_watchedUntil = 0;
    std::shared_ptr<Arrived> m_arrived = std::make_shared<Arrived>();
    /// The last board, and a number that changes with it.
    Json m_board;
    long long m_version = 0;
    /// The same for the questions.
    Json m_asks = Json::array();
    long long m_asksVersion = 0;
};

} // namespace next::services
