#pragma once
#include "nexthost/services/service.h"
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace next::services {

/// Why a service cannot be used now, as far as the host knows.
struct Mark {
    /// Empty or BadKey.
    Answer answer = Answer::Empty;
    int64_t since = 0;
    /// When it goes away by itself. 0 when nobody knows.
    int64_t until = 0;
};

enum class Standing { Ready, NotBuilt, Off, NoKey, KeyRefused, Empty, NotSetUp };
/// "ready", "not here yet", "off", "no key", "key refused", "no credit" or "not set up".
const char* NameOf(Standing standing);

/// What the person chose for the whole computer, and what the host learned of each service. In services/state.json, which never has
/// a key.
class Choices {
public:
    /// Returns what went wrong, empty when nothing did. A file that is not there is nothing wrong.
    std::string Read(const std::filesystem::path& file);
    /// Writes the file when something changed. Returns what went wrong.
    std::string Write();

    /// The services of a kind in the order of the person, with those that they never saw at the end. Only the script of
    /// the team comes behind the own one then, because at the end it would be asked after those that cost money.
    std::vector<std::string> Order(const ServiceList& services, Kind kind) const;
    /// Throws when a name is not of a service of this kind.
    void SetOrder(const ServiceList& services, Kind kind, const std::vector<std::string>& order);
    bool IsOn(const std::string& service) const;
    void Turn(const std::string& service, bool isOn);
    std::string ModelOf(const Service& service, Kind kind) const;
    /// An empty one is the one of the adapter again.
    void SetModel(const std::string& service, Kind kind, const std::string& model);

    /// Nothing when there is none, or when its time is over.
    std::optional<Mark> MarkOf(const std::string& service, int64_t now) const;
    /// Returns true when this is news for the person: it had no mark of this kind.
    bool Put(const std::string& service, const Mark& mark, int64_t now);
    void TakeMark(const std::string& service);
    Standing Of(const Service& service, Kind kind, bool hasKey, int64_t now) const;

    /// A number for a new job, which no other one had.
    long long NextJob();

private:
    struct Choice {
        bool isOn = true;
        std::map<std::string, std::string> models;
        std::optional<Mark> mark;
    };

    std::filesystem::path m_file;
    std::map<std::string, std::vector<std::string>> m_order;
    std::map<std::string, Choice> m_services;
    long long m_lastJob = 0;
    bool m_hasChanged = false;
};

/// "GPT has no credit until 18:00", for the person and for who asked.
std::string Words(const Service& service, Standing standing, int64_t until, int64_t now);
/// "until 18:00", with the day when it is not today. Empty for 0.
std::string UntilWords(int64_t until, int64_t now);

} // namespace next::services
