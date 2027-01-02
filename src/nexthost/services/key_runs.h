#pragma once
#include "nexthost/lend/desk.h"
#include "nexthost/services/jobs.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

/// The services with a key, for the team: each request of a colleague is a job of a runner like the one for the sessions, with files of
/// its own in services/lent/<number>/. The limits of each person are not here but in lend/uses.h. See docs/specs/team-network.md,
/// "AI services of others".
namespace next::services {

class KeyRuns : public lend::KeyMaker {
public:
    struct Outside {
        std::function<double()> steady;
        std::function<int64_t()> now;
        std::function<bool(const Service&)> hasKey;
        /// As Jobs::Outside::send, and never with the key in what the outcome says.
        std::function<void(const Service& service, WebRequest request, std::function<void(Outcome)> done)> send;
        /// The credit or the key of the person ended, which they should know.
        std::function<void(const std::string& text, const Service& service)> tellEmpty;
        /// What went wrong on the disk.
        std::function<void(const std::string& problem)> log;
    };

    /// Goes on with what the host before this one was making. The services, the choices and the ceiling live longer than this.
    KeyRuns(const ServiceList& services, Choices& choices, const Ceiling& ceiling, std::filesystem::path folder, Outside outside);
    ~KeyRuns() override;
    KeyRuns(const KeyRuns&) = delete;
    KeyRuns& operator=(const KeyRuns&) = delete;

    void Update();
    bool IsBusy() const { return m_jobs->IsBusy(); }

    std::vector<lend::Lendable> All() const override;
    std::expected<double, std::string> MostOf(const std::string& kind, const std::string& work, size_t pictures) const override;
    std::string WhyNot(const std::string& kind, double most) const override;
    std::string MakeLent(long long number, const std::string& kind, const std::vector<std::filesystem::path>& pictures, const std::filesystem::path& work, double most) override;
    lend::LentRun LookAtLent(long long number) const override;
    void KeepLent(std::set<long long> wanted) override;

private:
    /// The service and the kind of work that the name of a kind means, null when it cannot be lent.
    std::pair<const Service*, Kind> Meant(const std::string& kind) const;
    std::filesystem::path FolderOf(long long number) const { return m_folder / std::to_string(number); }
    const Job* JobOf(long long number) const;
    void Send(const Service& service, WebRequest request, std::function<void(Outcome)> done);
    /// Writes how those that ended were, and only then what is being made, so that no end is lost between the two. False when the
    /// disk did not take it.
    bool Write();
    std::string WriteEnd(const Job& job);
    /// Ends and deletes what nobody wants any more.
    void Tidy();

    const ServiceList& m_services;
    Choices& m_choices;
    const Ceiling& m_ceiling;
    std::filesystem::path m_folder;
    Outside m_outside;
    std::unique_ptr<Jobs> m_jobs;
    /// The most that each one that works can take, as it was counted when it was asked for.
    std::map<long long, double> m_most;
    /// Those whose end is on the disk.
    std::set<long long> m_ended;
    /// Nothing before somebody said which ones are wanted.
    std::optional<std::set<long long>> m_wanted;
    /// One that nobody wants still waits for its service, so its folder goes later.
    bool m_hasUnwanted = false;
    /// What its file has, and if the disk took the last one.
    std::string m_kept;
    bool m_isKept = true;
    /// What was not sent, because it could not be written down before. They hear of it in the next Update.
    std::vector<std::function<void(Outcome)>> m_unsent;
};

} // namespace next::services
