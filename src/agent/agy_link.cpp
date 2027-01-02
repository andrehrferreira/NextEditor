#include "agent/agy_link.h"
#include "agent/agent_link.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include <algorithm>
#include <ctime>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <wincred.h>
#else
#include <libsecret/secret.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

/// Without a folder it runs in the one of the person, never in the one that the editor was started from.
bool StartAgySubcommand(ChildProcess& process, const fs::path& program, std::vector<std::string> arguments, const fs::path& folder = {}, const fs::path& accountFolder = {}) {
    if (program.empty()) return false;
    fs::path executable = program;
    if (program.extension() == ".py") {
        executable = FindPython();
        if (executable.empty()) return false;
        arguments.insert(arguments.begin(), PathText(program));
    }
#ifdef _WIN32
    const std::wstring env;
    (void)accountFolder;
#else
    const std::wstring env = accountFolder.empty() ? std::wstring() : VariablesOfAgent(program, "HOME", accountFolder);
#endif
    return process.Start(executable, arguments, folder.empty() ? HomeOfUser() : folder, env, [](void* started) { GetAgentCeiling().Hold(started); });
}

int64_t ParseIsoUtc(const std::string& text) {
    if (text.size() < 19) return 0;
    std::tm tm{};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
#ifdef _WIN32
    if (sscanf_s(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
#else
    if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
#endif
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
#ifdef _WIN32
    const __time64_t epoch = _mkgmtime64(&tm);
#else
    const time_t epoch = ::timegm(&tm);
#endif
    return epoch > 0 ? static_cast<int64_t>(epoch) : 0;
}

} // namespace

fs::path AgyLink::Find() {
    std::error_code problem;
#ifdef _WIN32
    if (fs::path found = FindProgram(L"agy.exe"); fs::is_regular_file(found, problem)) return found;

    wchar_t localAppData[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH)) {
        const fs::path candidate = fs::path(localAppData) / "agy/bin/agy.exe";
        if (fs::is_regular_file(candidate, problem)) return candidate;
    }
#else
    if (fs::path found = FindProgram(L"agy"); fs::is_regular_file(found, problem)) return found;
#endif
    return {};
}

std::vector<AgyUsageLimit> AgyLink::ParseUsage(const std::string& text) {
    std::vector<AgyUsageLimit> limits;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> cols;
        size_t start = 0;
        while (true) {
            const size_t tab = line.find('\t', start);
            if (tab == std::string::npos) {
                cols.push_back(line.substr(start));
                break;
            }
            cols.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (cols.size() < 3) continue;
        AgyUsageLimit entry;
        entry.group = cols[0];
        entry.window = cols[1].substr(0, cols[1].find(" Remaining")); // the editor shows what is used
        if (cols[2] == "disabled") {
            entry.disabled = true;
        } else {
            double remaining = 0;
            try {
                remaining = std::stod(cols[2]);
            } catch (...) {
                continue;
            }
            entry.used = std::clamp(1.0 - (remaining / 100.0), 0.0, 1.0);
        }
        if (cols.size() >= 4 && !cols[3].empty()) entry.returns = ParseIsoUtc(cols[3]);
        limits.push_back(std::move(entry));
    }
    return limits;
}

std::vector<AgyModelInfo> AgyLink::ParseModels(const std::string& text) {
    std::vector<AgyModelInfo> models;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        const std::string id = line.substr(0, tab);
        const std::string name = line.substr(tab + 1);
        models.push_back({id, name.empty() ? id : name});
    }
    return models;
}

bool AgyLink::AskModels(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"models"});
}

std::vector<AgyMcpServer> AgyLink::ParseServers(const std::string& text) {
    std::vector<AgyMcpServer> servers;
    std::istringstream stream(text);
    std::string line;
    bool pastHeader = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::istringstream row(line);
        AgyMcpServer entry;
        if (!(row >> entry.name >> entry.type >> entry.status)) continue;
        if (!pastHeader && entry.name == "NAME" && entry.type == "TYPE") {
            pastHeader = true;
            continue;
        }
        std::getline(row, entry.command);
        if (const size_t first = entry.command.find_first_not_of(" \t"); first != std::string::npos) entry.command = entry.command.substr(first);
        else entry.command.clear();
        servers.push_back(std::move(entry));
    }
    return servers;
}

bool AgyLink::AskServers(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"mcp", "list"});
}

bool AgyLink::SetServerEnabled(ChildProcess& process, const fs::path& program, const std::string& name, bool isOn) {
    if (name.empty()) return false;
    return StartAgySubcommand(process, program, {"mcp", isOn ? "enable" : "disable", name});
}

int64_t ParseLocalDateTime(const std::string& date, const std::string& time) {
    if (date.size() < 10 || time.size() < 5) return 0;
    std::tm tm{};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
#ifdef _WIN32
    if (sscanf_s(date.c_str(), "%4d-%2d-%2d", &year, &month, &day) != 3) return 0;
    if (sscanf_s(time.c_str(), "%2d:%2d", &hour, &minute) != 2) return 0;
#else
    if (std::sscanf(date.c_str(), "%4d-%2d-%2d", &year, &month, &day) != 3) return 0;
    if (std::sscanf(time.c_str(), "%2d:%2d", &hour, &minute) != 2) return 0;
#endif
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_isdst = -1;
#ifdef _WIN32
    const __time64_t epoch = _mktime64(&tm);
#else
    const time_t epoch = std::mktime(&tm);
#endif
    return epoch > 0 ? static_cast<int64_t>(epoch) : 0;
}

std::vector<AgyConversationInfo> AgyLink::ParseConversations(const std::string& text) {
    std::vector<AgyConversationInfo> list;
    std::istringstream stream(text);
    std::string line;
    bool pastHeader = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream row(line);
        std::string id, sizeVal, sizeUnit, date, time, status;
        if (!(row >> id)) continue;
        if (!pastHeader && id == "ID") {
            pastHeader = true;
            continue;
        }
        if (!pastHeader) continue;
        if (!(row >> sizeVal >> sizeUnit >> date >> time >> status)) continue;
        if (id.size() < 8) continue;
        std::string title;
        std::getline(row, title);
        if (const size_t first = title.find_first_not_of(" \t"); first != std::string::npos) title = title.substr(first);
        else title.clear();
        list.push_back({std::move(id), ParseLocalDateTime(date, time), std::move(title)});
    }
    return list;
}

bool AgyLink::AskConversations(ChildProcess& process, const fs::path& program, int limit) {
    return StartAgySubcommand(process, program, {"conversations", "list", "--limit", std::to_string(limit)});
}

bool AgyLink::AskAside(ChildProcess& process, const fs::path& program, const fs::path& folder, const std::string& question) {
    if (question.empty()) return false;
    return StartAgySubcommand(process, program, {"-p", "/btw " + question, "--output-format", "text"}, folder);
}

bool AgyLink::AskTitle(ChildProcess& process, const fs::path& program, const fs::path& folder, const std::string& prompt) {
    if (prompt.empty()) return false;
    const std::string request = "Reply with ONLY a concise 3-6 word title (no quotes, no punctuation at the end) for this user request:\n" + prompt.substr(0, 600);
    return StartAgySubcommand(process, program, {"-p", request, "--output-format", "text", "--disable-slash-commands", "--no-server"}, folder);
}

bool AgyLink::AskUsage(ChildProcess& process, const fs::path& program, const fs::path& accountFolder) {
    return StartAgySubcommand(process, program, {"usage"}, {}, accountFolder);
}

namespace {

std::string SecretKeyFor(const std::string& accountId) {
    return accountId.empty() ? std::string("default") : accountId;
}

#ifdef _WIN32

std::wstring WideOfUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::optional<std::string> ReadCred(const std::wstring& target) {
    PCREDENTIALW cred = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred) || !cred) return std::nullopt;
    std::string value;
    if (cred->CredentialBlob && cred->CredentialBlobSize > 0)
        value.assign(reinterpret_cast<const char*>(cred->CredentialBlob), cred->CredentialBlobSize);
    CredFree(cred);
    return value;
}

bool WriteCred(const std::wstring& target, const std::wstring& user, const std::string& value) {
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(target.c_str());
    cred.UserName = const_cast<LPWSTR>(user.c_str());
    cred.CredentialBlobSize = static_cast<DWORD>(value.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(value.data()));
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&cred, 0) != FALSE;
}

bool DeleteCred(const std::wstring& target) {
    return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) != FALSE;
}

constexpr const wchar_t* kActiveTarget = L"gemini:antigravity-unified";
constexpr const wchar_t* kActiveUser = L"antigravity-unified";

std::wstring SavedTarget(const std::string& accountId) {
    return L"nexteditor-antigravity:" + WideOfUtf8(SecretKeyFor(accountId));
}

#else

const SecretSchema* AgySecretSchema() {
    static const SecretSchema schema = {
        "org.freedesktop.Secret.Generic",
        SECRET_SCHEMA_NONE,
        {
            {"service", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {"username", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
    };
    return &schema;
}

std::optional<std::string> ReadSecret(const char* service, const std::string& username) {
    GError* error = nullptr;
    gchar* value = secret_password_lookup_sync(AgySecretSchema(), nullptr, &error, "service", service, "username", username.c_str(), nullptr);
    if (error) {
        g_error_free(error);
        return std::nullopt;
    }
    if (!value) return std::nullopt;
    std::string out(value);
    secret_password_free(value);
    return out;
}

bool WriteSecret(const char* service, const std::string& username, const std::string& label, const std::string& value) {
    GError* error = nullptr;
    const gboolean ok = secret_password_store_sync(AgySecretSchema(), SECRET_COLLECTION_DEFAULT, label.c_str(), value.c_str(), nullptr, &error, "service", service, "username", username.c_str(), nullptr);
    if (error) {
        g_error_free(error);
        return false;
    }
    return ok == TRUE;
}

bool ClearSecret(const char* service, const std::string& username) {
    GError* error = nullptr;
    const gboolean ok = secret_password_clear_sync(AgySecretSchema(), nullptr, &error, "service", service, "username", username.c_str(), nullptr);
    if (error) {
        g_error_free(error);
        return false;
    }
    return ok == TRUE;
}

constexpr const char* kActiveService = "gemini";
constexpr const char* kActiveUser = "antigravity-unified";
constexpr const char* kSavedService = "nexteditor-antigravity";

#endif

} // namespace

std::optional<std::string> AgyLink::ReadActiveSecret() {
#ifdef _WIN32
    return ReadCred(kActiveTarget);
#else
    return ReadSecret(kActiveService, kActiveUser);
#endif
}

bool AgyLink::WriteActiveSecret(const std::string& secret) {
#ifdef _WIN32
    return WriteCred(kActiveTarget, kActiveUser, secret);
#else
    return WriteSecret(kActiveService, kActiveUser, "Password for 'antigravity-unified' on 'gemini'", secret);
#endif
}

bool AgyLink::ClearActiveSecret() {
#ifdef _WIN32
    return DeleteCred(kActiveTarget);
#else
    return ClearSecret(kActiveService, kActiveUser);
#endif
}

bool AgyLink::HasSavedSecretFor(const std::string& accountId) {
#ifdef _WIN32
    return ReadCred(SavedTarget(accountId)).has_value();
#else
    return ReadSecret(kSavedService, SecretKeyFor(accountId)).has_value();
#endif
}

bool AgyLink::SaveActiveSecretFor(const std::string& accountId) {
    const std::optional<std::string> active = ReadActiveSecret();
    if (!active || active->empty()) return false;
#ifdef _WIN32
    const std::string key = SecretKeyFor(accountId);
    return WriteCred(SavedTarget(accountId), WideOfUtf8(key), *active);
#else
    const std::string key = SecretKeyFor(accountId);
    return WriteSecret(kSavedService, key, "NextEditor Antigravity account: " + key, *active);
#endif
}

bool AgyLink::ActivateSecretFor(const std::string& accountId) {
#ifdef _WIN32
    const std::optional<std::string> saved = ReadCred(SavedTarget(accountId));
#else
    const std::optional<std::string> saved = ReadSecret(kSavedService, SecretKeyFor(accountId));
#endif
    if (!saved || saved->empty()) return false;
    return WriteActiveSecret(*saved);
}

bool AgyLink::ForgetSecretFor(const std::string& accountId) {
#ifdef _WIN32
    return DeleteCred(SavedTarget(accountId));
#else
    return ClearSecret(kSavedService, SecretKeyFor(accountId));
#endif
}

} // namespace next
