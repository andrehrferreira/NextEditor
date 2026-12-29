#pragma once
#include "nexthost/services/service.h"
#include "platform/secret_text.h"
#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace next::services {

/// The keys of the services: in one file that Windows encrypts for this user, and in memory that Windows encrypts for this process.
/// Nothing here gives a value to anybody but SendWeb.
class KeyBook {
public:
    /// Returns what went wrong, without any value. A file that cannot be opened stays beside the new one.
    std::string Read(const std::filesystem::path& file);
    bool Has(const std::string& service) const { return m_keys.contains(service); }
    /// Takes a key that a window sealed, and writes the file. Throws when it is no key, or when it could not be written; then the one
    /// of before stays.
    void Set(const std::string& service, const std::string& sealed);
    void Forget(const std::string& service);
    /// For SendWeb, with the only addresses that they go to.
    WebKeys For(const Service& service) const;

private:
    using Secrets = std::map<std::string, std::shared_ptr<const SecretText>>;
    void Write(const Secrets& keys) const;

    std::filesystem::path m_file;
    Secrets m_keys;
};

} // namespace next::services
