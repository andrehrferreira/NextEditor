#include "agent/provider_accounts.h"
#include "agent/claude_link.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>

namespace next {
namespace {

namespace fs = std::filesystem;

std::string MakeSlug(const std::string& name) {
    std::string slug;
    for (unsigned char c : name) {
        if (std::isalnum(c)) slug.push_back(static_cast<char>(std::tolower(c)));
        else if (!slug.empty() && slug.back() != '-') slug.push_back('-');
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug;
}

} // namespace

ProviderAccounts::Bucket& ProviderAccounts::Ensure(const std::string& providerId) {
    Bucket& bucket = m_buckets[providerId];
    if (bucket.accounts.empty()) bucket.accounts.push_back({"", "Default", {}});
    return bucket;
}

const ProviderAccounts::Bucket& ProviderAccounts::EnsureConst(const std::string& providerId) const {
    Bucket& bucket = m_buckets[providerId];
    if (bucket.accounts.empty()) bucket.accounts.push_back({"", "Default", {}});
    return bucket;
}

void ProviderAccounts::Open(const fs::path& home, const Json& saved) {
    m_home = home;
    m_buckets.clear();
    const Json& providers = PartOf(saved, "providers");
    if (!providers.is_object()) return;
    for (const auto& [providerId, data] : providers.items()) {
        if (!data.is_object()) continue;
        Bucket& bucket = Ensure(providerId);
        bucket.activeId = TextOf(data, "active");
        const Json& list = PartOf(data, "list");
        if (list.is_array()) {
            for (const Json& each : list) {
                const std::string id = TextOf(each, "id");
                const std::string name = TextOf(each, "name");
                const std::string folder = TextOf(each, "folder");
                if (id.empty() || name.empty() || folder.empty()) continue;
                bucket.accounts.push_back({id, name, PathFrom(folder)});
            }
        }
        if (!std::ranges::contains(bucket.accounts, bucket.activeId, &ProviderAccount::id)) bucket.activeId.clear();
    }
}

Json ProviderAccounts::Saved() const {
    Json providers = Json::object();
    for (const auto& [providerId, bucket] : m_buckets) {
        Json list = Json::array();
        for (const ProviderAccount& acc : bucket.accounts) {
            if (acc.id.empty()) continue;
            list.push_back({{"id", acc.id}, {"name", acc.name}, {"folder", PathText(acc.folder)}});
        }
        if (!list.empty() || !bucket.activeId.empty())
            providers[providerId] = {{"active", bucket.activeId}, {"list", std::move(list)}};
    }
    return providers;
}

const std::vector<ProviderAccount>& ProviderAccounts::List(const std::string& providerId) const {
    return EnsureConst(providerId).accounts;
}

const ProviderAccount& ProviderAccounts::Active(const std::string& providerId) const {
    const Bucket& bucket = EnsureConst(providerId);
    for (const ProviderAccount& acc : bucket.accounts)
        if (acc.id == bucket.activeId) return acc;
    return bucket.accounts.front();
}

fs::path ProviderAccounts::ActiveFolder(const std::string& providerId) const {
    return Active(providerId).folder;
}

void ProviderAccounts::Use(const std::string& providerId, const std::string& accountId) {
    Bucket& bucket = Ensure(providerId);
    if (std::ranges::contains(bucket.accounts, accountId, &ProviderAccount::id)) bucket.activeId = accountId;
}

std::string ProviderAccounts::AddNew(const std::string& providerId, const std::string& name) {
    const std::string slug = MakeSlug(name);
    if (slug.empty()) return "Account name needs at least one letter or number";
    Bucket& bucket = Ensure(providerId);
    if (std::ranges::contains(bucket.accounts, slug, &ProviderAccount::id)) return "An account with that name already exists";
    if (m_home.empty()) return "No home folder available for accounts";

    const fs::path folder = m_home / ".nexteditor/accounts" / MakeSlug(providerId) / slug;
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) return "Could not create account folder: " + ec.message();

    bucket.accounts.push_back({slug, name, folder});
    bucket.activeId = slug;
    return "";
}

void ProviderAccounts::Forget(const std::string& providerId, const std::string& accountId) {
    if (accountId.empty()) return;
    Bucket& bucket = Ensure(providerId);
    std::erase_if(bucket.accounts, [&](const ProviderAccount& acc) { return acc.id == accountId; });
    if (bucket.activeId == accountId) bucket.activeId.clear();
}

} // namespace next
