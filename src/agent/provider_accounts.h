#pragma once
#include "platform/json_text.h"
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace next {

/// One isolated account folder for a non-Claude agent provider.
/// The editor never reads credentials from inside the folder — it only passes
/// the folder path via the provider's CLI home env var or flags.
struct ProviderAccount {
    std::string id;
    std::string name;
    /// Empty for the provider's default config directory.
    std::filesystem::path folder;
};

/// Manages per-provider isolated account folders (e.g. Antigravity, OpenCode, Gemini, Kimi, Codex, custom ACP).
class ProviderAccounts {
public:
    void Open(const std::filesystem::path& home, const Json& saved);
    Json Saved() const;

    const std::vector<ProviderAccount>& List(const std::string& providerId) const;
    const ProviderAccount& Active(const std::string& providerId) const;
    std::filesystem::path ActiveFolder(const std::string& providerId) const;

    void Use(const std::string& providerId, const std::string& accountId);
    /// Creates an isolated folder under `<home>/.nexteditor/accounts/<providerId>/<slug>`. Returns error message or empty.
    std::string AddNew(const std::string& providerId, const std::string& name);
    /// Removes an account from the list while leaving its folder untouched on disk.
    void Forget(const std::string& providerId, const std::string& accountId);

private:
    struct Bucket {
        std::vector<ProviderAccount> accounts;
        std::string activeId;
    };

    Bucket& Ensure(const std::string& providerId);
    const Bucket& EnsureConst(const std::string& providerId) const;

    std::filesystem::path m_home;
    mutable std::map<std::string, Bucket, std::less<>> m_buckets;
};

} // namespace next
