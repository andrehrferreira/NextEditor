#pragma once
#include "nexthost/lend/desk.h"
#include "nexthost/services/bring.h"
#include "nexthost/services/jobs.h"
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

/// The 3D script that somebody of the team lends, as one service for all of their PCs. The part with the network asks them, and this
/// one only looks at how it is and brings the files into the project. See docs/specs/ai-services.md.
namespace next::services {

inline constexpr const char* kTeamScript = "team-script";

class TeamScript {
public:
    ~TeamScript();

    /// Stands for the part with the network, in a check.
    void StandIn(std::unique_ptr<lend::Borrower> standIn) { m_standIn = std::move(standIn); }
    bool IsLent() const;
    /// Why nobody can make this work now, empty when somebody can.
    std::string WhyNot(const Work& work) const;
    /// Asks the team for the next run of a job, or finds what a host before this one asked. Never waits.
    Outcome Begin(const Job& job);
    Outcome Look(const Job& job) { return LookAt(job, job.handle); }
    /// Gives up what belongs to no job any more, and is not one of `wanted` of TeamKeys. Call it when that is on the disk.
    void Tidy(const std::vector<std::unique_ptr<Job>>& jobs, std::set<std::string> wanted);
    /// Null while the part with the network is not there.
    lend::Borrower* Borrower() const { return m_standIn ? m_standIn.get() : lend::TheDesk().borrower; }

private:
    Outcome LookAt(const Job& job, const std::string& name);

    std::unique_ptr<lend::Borrower> m_standIn;
    std::map<std::string, std::shared_ptr<own::Bringing>> m_brought;
};

/// For a check without a network. `folder` has what the test says: lends.json while somebody lends, and a folder for each thing that
/// was asked, with its state.json. What was asked goes to asked.txt there.
std::unique_ptr<lend::Borrower> StandInBorrower(const std::filesystem::path& folder);

} // namespace next::services
