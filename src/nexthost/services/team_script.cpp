#include "nexthost/services/team_script.h"
#include "nexthost/services/project_files.h"
#include <algorithm>
#include <format>
#include <set>
#include <utility>

namespace next::services {
namespace {

Outcome No(std::string reason) { return {.answer = Answer::Refused, .reason = std::move(reason)}; }

/// The run that a job is at. It is the same after the end of the host, so what was asked is found again.
std::string RunOf(const Job& job) { return std::format("{}-{}", job.id, job.made + 1); }

} // namespace

TeamScript::~TeamScript() {
    for (const auto& [name, brought] : m_brought) brought->isStopped = true;
}

bool TeamScript::IsLent() const { return Borrower() && Borrower()->IsLent(); }

std::string TeamScript::WhyNot(const Work& work) const {
    if (!Borrower()) return lend::kNobodyLends;
    size_t largest = 0;
    for (const Work::Picture& picture : work.from) largest = std::max(largest, picture.bytes.size());
    return Borrower()->WhyNotAsk(work.from.size(), largest);
}

Outcome TeamScript::Begin(const Job& job) {
    if (!Borrower()) return No(lend::kNobodyLends);
    const std::string name = RunOf(job);
    try {
        if (Borrower()->LookAt(name).state == lend::Asked::State::None) {
            // Read again and not kept from before, because the host may be another one since.
            std::vector<lend::Picture> pictures;
            for (const std::string& from : job.from) {
                Work::Picture picture = ReadPicture(job.project, from);
                pictures.push_back({std::move(picture.type), std::move(picture.bytes)});
            }
            if (const std::string why = Borrower()->Ask(name, pictures, job.work->prompt); !why.empty()) return No(why);
        }
    } catch (const std::exception& wrong) {
        return No(wrong.what());
    }
    Outcome outcome = LookAt(job, name);
    outcome.handle = name;
    return outcome;
}

Outcome TeamScript::LookAt(const Job& job, const std::string& name) {
    using State = lend::Asked::State;
    const lend::Asked asked = Borrower() ? Borrower()->LookAt(name) : lend::Asked();
    switch (asked.state) {
    case State::None: return No("What was asked of the team is gone, and it was not asked for again");
    case State::Failed: return No(asked.why);
    case State::Works: return {.answer = Answer::Working, .progress = asked.progress};
    case State::Made: break;
    }
    std::shared_ptr<own::Bringing>& brought = m_brought[name];
    if (!brought) {
        std::vector<std::filesystem::path> files;
        for (const lend::LentRun::File& file : asked.files) files.push_back(file.path);
        brought = own::Bring(job, name, asked.folder, [files = std::move(files)] { return files; });
    }
    Outcome outcome = own::OutcomeOf(*brought);
    if (outcome.answer == Answer::Done) outcome.note = std::format("Made by Our 3D on {}", asked.pc);
    return outcome;
}

void TeamScript::Tidy(const std::vector<std::unique_ptr<Job>>& jobs, std::set<std::string> wanted) {
    if (!Borrower()) return;
    for (const auto& job : jobs)
        if (job->state == Job::State::Working && job->service == kTeamScript) wanted.insert(RunOf(*job));
    std::erase_if(m_brought, [&](const auto& each) {
        const auto& [name, brought] = each;
        if (wanted.contains(name)) return false;
        if (brought->isDone) return true;
        brought->isStopped = true;
        wanted.insert(name); // its folder is still being read
        return false;
    });
    Borrower()->KeepAsked(std::move(wanted));
}

} // namespace next::services
