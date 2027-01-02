#pragma once
#include "agent/accounts.h"
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace next {

/// Up to which part of the week the editor may use each account, and how much of it was used when somebody last looked. All windows have the same
/// file, so a ceiling counts for them at once, and an editor that starts again knows the use before its first request. It is a file of its own because
/// an editor of before writes the list of the accounts without what it does not know. Only the person changes a ceiling: no setting, tool or mod does.
class AccountCeilings {
public:
    struct Entry {
        /// Percent of the week.
        int most = kNoCeiling;
        /// Since when it holds the account back, 0 while it does not.
        int64_t since = 0;
        std::vector<AccountLimit> limits;
        /// When they were read, 0 for never.
        int64_t read = 0;
    };

    static std::string KeyOf(const Account& account) { return "claude/" + account.Id(); }

    /// `store` is the folder of the settings. Without one they are only of this window.
    void Open(const std::filesystem::path& store);
    /// Takes what another window wrote, at most once in a second.
    void Update(double now);
    /// Null for an account without a ceiling.
    const Entry* Find(std::string_view key) const;
    int Of(std::string_view key) const;
    /// For the hand of the person only. Returns what went wrong, and then the ceiling stays as it was.
    std::string Set(const std::string& key, int percent, const std::vector<AccountLimit>& limits, int64_t read);
    /// A newer reading of an account with a ceiling, for the other windows and for the next start.
    void Tell(const std::string& key, const std::vector<AccountLimit>& limits, int64_t read);

private:
    using Entries = std::map<std::string, Entry, std::less<>>;
    /// Writes the file anew with one account changed. False when it could not.
    bool Write(const std::string& key, const Entry& entry, unsigned long wait);

    std::filesystem::path m_file;
    std::filesystem::file_time_type m_seen{};
    Entries m_entries;
    double m_nextLook = 0;
};

} // namespace next
