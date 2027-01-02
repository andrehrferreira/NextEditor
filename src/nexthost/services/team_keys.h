#pragma once
#include "nexthost/services/jobs.h"
#include "nexthost/services/team_script.h"
#include <deque>
#include <memory>
#include <set>
#include <string>
#include <vector>

/// The services with a key that others of the team lend, as services of the person: each PC and service is one of the list, such as
/// "openai@1a2b3c4d5e6f7081" with the name "GPT of Rui". See docs/specs/team-network.md, "AI services of others".
namespace next::services {

class TeamKeys {
public:
    explicit TeamKeys(const TeamScript& team) : m_team(team) {}

    /// Brings the list up to date with what the team lends now. One that is lent no more stays in it without a kind of work, because a
    /// job can be at it.
    void Look(ServiceList& services);
    /// Adds those that the kept jobs are at, before Jobs::Resume: a PC says what it lends only when it is connected.
    void Know(ServiceList& services, const Json& kept);
    /// Its PC is on and lends it.
    bool Lends(const Service& service) const;
    std::string WhyNot(const Service& service, const Job& job) const;
    /// The same of the least that can be asked for.
    std::string WhyNot(const Service& service, Kind kind) const;
    /// What is left of it by kind, and how it is, for the page.
    Json StateOf(const Service& service) const;
    /// Asks once for all that is missing of a job, or finds what a host before this one asked. Empty means that nothing was made there.
    Outcome Begin(const Service& service, const Job& job);
    Outcome LookAt(const Service& service, const Job& job) const;
    /// The names of the requests that a job waits for, for TeamScript::Tidy.
    static std::set<std::string> Wanted(const std::vector<std::unique_ptr<Job>>& jobs);

private:
    /// Adds it when it is not there yet.
    Service& Put(ServiceList& services, const std::string& id, const std::string& name, const std::string& lender);
    const char* Text(const std::string& text);

    const TeamScript& m_team;
    /// The ids and the names, which the services only point to. It only grows, as the list does.
    std::deque<std::string> m_texts;
};

} // namespace next::services
