#pragma once
#include "nexthost/services/service.h"
#include "platform/secret_text.h"
#include <filesystem>
#include <string>
#include <vector>

/// The keys of the services in the .env files of a folder, for the import that the person starts. The files are only read. What is
/// told of them is names: a value is only in memory that is cleared after use.
namespace next::services {

/// A variable of a file that has the key of a service.
struct EnvKey {
    /// From the folder, with "/".
    std::string file;
    std::string variable;
    std::string service;
    /// Number of the first one of this service with the same key, or its own.
    size_t same = 0;
    /// A name says that it belongs to a server, so it may not be a key for this computer.
    bool isOfServer = false;
};

struct EnvLook {
    std::vector<EnvKey> keys;
    int files = 0;
    /// Variables that no service here knows. Their names go nowhere.
    int others = 0;
    /// Known variables with nothing, a placeholder or the name of another variable in them.
    int withoutKey = 0;
    /// A limit was reached, so there may be more.
    bool isCut = false;
};

/// Looks in the folder and three levels below it, but in no link, no package, no build and no repository inside of it. Throws when
/// there is no such folder.
EnvLook LookForKeys(const std::filesystem::path& folder, const std::vector<Service>& services);
/// Puts the key of the service in `key`. Throws, with names only, when it is not where LookForKeys would find it.
void ReadEnvKey(const std::filesystem::path& folder, const std::string& file, const std::string& variable, const Service& service, Wiped& key);

} // namespace next::services
