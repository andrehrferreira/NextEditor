#pragma once
#include "nexthost/services/service.h"
#include "platform/secret_text.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next::services {

/// The keys of the services: in one file that Windows encrypts for this user, and in memory that Windows encrypts for this process.
/// Nothing here gives a value to anybody but SendWeb.
///
/// The host and the address of the models of each window write the same file. So every change reads it again and writes it in one
/// FileTurn, and who only uses the keys calls Look now and then.
class KeyBook {
public:
    /// The file from now on, which the next Look reads.
    void Open(const std::filesystem::path& file) { m_file = file; }
    /// Reads the file if somebody wrote it since the last time, which costs one question about its time when nobody did. Waits up to
    /// `wait` milliseconds for who is writing it. Returns the services whose key came, went or is another one now. While the file
    /// cannot be read the keys of before stay, and the next Look tries again.
    std::vector<std::string> Look(unsigned long wait = 0);
    /// What is wrong with the file, without any value. Empty when nothing is.
    const std::string& Problem() const { return m_problem; }
    bool Has(const std::string& service) const { return m_keys.contains(service); }
    /// Takes a key that a window sealed, and writes the file. Throws when it is no key, or when the file could not be read or written;
    /// then the one of before stays. A file that Windows does not open for this user goes aside, to .old.dat.
    void Set(const std::string& service, const std::string& sealed);
    void Forget(const std::string& service);
    /// For SendWeb, with the only addresses that they go to.
    WebKeys For(const Service& service) const;

private:
    using Secrets = std::map<std::string, std::shared_ptr<const SecretText>>;
    /// Reads the file, in the turn of who calls. False when it is there and cannot be read at this moment.
    bool Load();
    /// Reads the newest, changes it and writes it, while nobody else does.
    void Change(const std::function<void(Secrets&)>& change);
    void Write(const Secrets& keys);

    std::filesystem::path m_file;
    Secrets m_keys;
    /// The time of the file as it was read, nothing without one.
    std::optional<std::filesystem::file_time_type> m_written;
    /// The file was read, and it is not one of these keys. It stays as it is until there is a new one to write.
    bool m_isBroken = false;
    std::string m_problem;
    /// What others changed, for the next Look.
    std::vector<std::string> m_changed;
};

} // namespace next::services
