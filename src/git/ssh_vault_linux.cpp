#if !defined(_WIN32)

#include "git/ssh_vault.h"
#include "git/askpass.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include "platform/secret_text.h"
#include "ui/secret_field.h"
#include "ui/widgets.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <imgui.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr int64_t kLifetimeSeconds = 24 * 60 * 60;

int64_t NowSeconds() {
    using clock = std::chrono::system_clock;
    return std::chrono::duration_cast<std::chrono::seconds>(clock::now().time_since_epoch()).count();
}

void WipeString(std::string& s) {
    if (!s.empty()) ::explicit_bzero(s.data(), s.size());
    s.clear();
}

fs::path RuntimeDir() {
    fs::path dir;
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) dir = fs::path(xdg) / "nexteditor";
    else dir = fs::path("/tmp") / ("nexteditor-" + std::to_string(::getuid()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    ::chmod(dir.c_str(), 0700);
    return dir;
}

fs::path VaultFilePath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) return fs::path(xdg) / "NextEditor/ssh-vault.sealed";
    if (const char* home = std::getenv("HOME"); home && *home) return fs::path(home) / ".config/NextEditor/ssh-vault.sealed";
    return {};
}

std::string RandomToken() {
    std::array<unsigned char, 24> bytes{};
    if (::getrandom(bytes.data(), bytes.size(), 0) != static_cast<ssize_t>(bytes.size())) return {};
    return HexOf({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
}

std::vector<fs::path> FindUserSshKeys() {
    std::vector<fs::path> keys;
    const fs::path home = HomeOfUser();
    if (home.empty()) return keys;
    const fs::path sshDir = home / ".ssh";
    std::error_code ec;
    if (!fs::is_directory(sshDir, ec)) return keys;
    for (const auto& entry : fs::directory_iterator(sshDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (name.ends_with(".pub") || name == "known_hosts" || name == "known_hosts.old" ||
            name == "config" || name == "authorized_keys" || name == "environment") {
            continue;
        }
        const std::string content = ReadFile(entry.path());
        if (content.find("PRIVATE KEY-----") != std::string::npos) {
            keys.push_back(entry.path());
        }
    }
    std::ranges::sort(keys);
    return keys;
}

} // namespace

struct SshVault::Shared {
    std::mutex mutex;
    std::atomic<bool> stopping = false;
    bool isOpen = false;
    fs::path keygen;
    fs::path askpassProgram;
    fs::path sockPath;
    std::string pipeName;
    std::string token;
    int listenFd = -1;
    std::thread serverThread;
    std::map<std::string, std::string> passphrases;
    int64_t expires = 0;

    void LoadSealed() {
        const fs::path file = VaultFilePath();
        if (file.empty() || !fs::exists(file)) return;
        const std::string hex = ReadFile(file);
        const auto raw = FromHex(hex);
        if (!raw) return;
        Wiped plain;
        if (!Unseal(*raw, plain)) return;
        const Json doc = Json::parse(plain.text, nullptr, false);
        if (!doc.is_object()) return;
        const int64_t exp = doc.value("expires", int64_t{0});
        if (exp <= NowSeconds()) {
            std::error_code ec;
            fs::remove(file, ec);
            return;
        }
        expires = exp;
        if (doc.contains("keys") && doc["keys"].is_object()) {
            for (const auto& [k, v] : doc["keys"].items()) {
                if (v.is_string()) passphrases[k] = v.get<std::string>();
            }
        }
    }

    void SaveSealed() const {
        const fs::path file = VaultFilePath();
        if (file.empty()) return;
        if (passphrases.empty() || expires <= NowSeconds()) {
            std::error_code ec;
            fs::remove(file, ec);
            return;
        }
        Json keys = Json::object();
        for (const auto& [k, v] : passphrases) keys[k] = v;
        Wiped plain;
        plain.text = Json{{"expires", expires}, {"keys", std::move(keys)}}.dump();
        const std::string sealed = Seal(plain);
        if (sealed.empty()) return;
        WriteWhole(file, HexOf(sealed));
        ::chmod(file.c_str(), 0600);
    }

    void ClearUnlocked() {
        for (auto& [key, secret] : passphrases) WipeString(secret);
        passphrases.clear();
        expires = 0;
        const fs::path file = VaultFilePath();
        if (!file.empty()) {
            std::error_code ec;
            fs::remove(file, ec);
        }
    }

    std::string LookupForPrompt(const std::string& prompt) {
        const std::scoped_lock lock(mutex);
        if (expires > 0 && NowSeconds() >= expires) {
            ClearUnlocked();
            return {};
        }
        for (const auto& [key, secret] : passphrases) {
            if (prompt.find(key) != std::string::npos || prompt.find(fs::path(key).filename().string()) != std::string::npos) {
                return secret;
            }
        }
        return {};
    }

    void ServeClient(int fd) {
        std::string req(askpass::kLongest, '\0');
        size_t total = 0;
        while (total < req.size()) {
            const ssize_t n = ::read(fd, req.data() + total, req.size() - total);
            if (n <= 0) break;
            total += static_cast<size_t>(n);
        }
        req.resize(total);
        const size_t nl = req.find('\n');
        std::string reply;
        if (nl != std::string::npos && IsSameSecret(std::string_view(req.data(), nl), token)) {
            const std::string prompt = req.substr(nl + 1);
            std::string secret = LookupForPrompt(prompt);
            if (!secret.empty()) {
                reply.push_back(askpass::kAnswered);
                reply += secret;
                WipeString(secret);
            } else {
                reply.push_back(askpass::kRefused);
                reply += "key is locked";
            }
        } else {
            reply.push_back(askpass::kRefused);
            reply += "invalid token";
        }
        ::write(fd, reply.data(), reply.size());
        WipeString(reply);
        WipeString(req);
        ::close(fd);
    }

    void StopServer() {
        stopping = true;
        if (listenFd >= 0) {
            ::shutdown(listenFd, SHUT_RDWR);
            ::close(listenFd);
            listenFd = -1;
        }
        if (serverThread.joinable()) serverThread.join();
        if (!sockPath.empty()) {
            std::error_code ec;
            fs::remove(sockPath, ec);
            sockPath.clear();
        }
    }

    ~Shared() {
        StopServer();
        for (auto& [key, secret] : passphrases) WipeString(secret);
        passphrases.clear();
        WipeString(token);
    }
};

struct SshVault::Question {
    std::string key;
    std::string prompt;
    bool isPreUnlock = false;
};

SshVault::SshVault() : m_shared(std::make_shared<Shared>()), m_typed(std::make_unique<Typed>()) {
    m_typed->fill(0);
}

SshVault::~SshVault() {
    if (m_typed) ::explicit_bzero(m_typed->data(), m_typed->size());
}

void SshVault::Open(App& /*app*/) {
    const std::scoped_lock lock(m_shared->mutex);
    if (m_shared->isOpen) return;
    m_shared->keygen = FindProgram(L"ssh-keygen");
    m_shared->askpassProgram = OwnProgram().parent_path() / "nextaskpass";
    m_shared->token = RandomToken();
    m_shared->pipeName = std::format("NextSsh-{}", ::getpid());
    m_shared->sockPath = RuntimeDir() / (m_shared->pipeName + ".sock");
    m_shared->LoadSealed();

    struct sockaddr_un addr{};
    const std::string s = m_shared->sockPath.string();
    if (s.size() < sizeof(addr.sun_path)) {
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd >= 0) {
            addr.sun_family = AF_UNIX;
            std::memcpy(addr.sun_path, s.c_str(), s.size());
            std::error_code ec;
            fs::remove(m_shared->sockPath, ec);
            if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 && ::listen(fd, 8) == 0) {
                ::chmod(m_shared->sockPath.c_str(), 0600);
                m_shared->listenFd = fd;
                m_shared->stopping = false;
                auto shared = m_shared;
                m_shared->serverThread = std::thread([shared] {
                    while (!shared->stopping) {
                        struct pollfd pfd{shared->listenFd, POLLIN, 0};
                        if (::poll(&pfd, 1, 200) <= 0) continue;
                        const int clientFd = ::accept(shared->listenFd, nullptr, nullptr);
                        if (clientFd >= 0) shared->ServeClient(clientFd);
                    }
                });
                ::setenv("SSH_ASKPASS", m_shared->askpassProgram.c_str(), 1);
                ::setenv("SSH_ASKPASS_REQUIRE", "force", 1);
                ::setenv("NEXTEDITOR_SSH_PIPE", m_shared->pipeName.c_str(), 1);
                ::setenv("NEXTEDITOR_SSH_TOKEN", m_shared->token.c_str(), 1);
                m_shared->isOpen = true;
                return;
            } else {
                ::close(fd);
            }
        }
    }
    m_shared->isOpen = true;
}

void SshVault::Update(App& /*app*/) {
    const std::scoped_lock lock(m_shared->mutex);
    if (m_shared->expires > 0 && NowSeconds() >= m_shared->expires) {
        m_shared->ClearUnlocked();
    }
}

void SshVault::AskToUnlock() {
    m_keys = FindUserSshKeys();
    m_chosen = 0;
    m_problem.clear();
    m_typed->fill(0);
    m_question = std::make_shared<Question>();
    m_question->isPreUnlock = true;
    m_question->prompt = "Unlock an SSH key for 24 hours (encrypted via OpenSSL AES-256-GCM + Secret Service keyring)";
    if (!m_keys.empty()) m_question->key = PathText(m_keys[0]);
    m_takesFocus = true;
}

void SshVault::Lock(App& /*app*/) {
    const std::scoped_lock lock(m_shared->mutex);
    m_shared->ClearUnlocked();
}

bool SshVault::IsOpen() const {
    const std::scoped_lock lock(m_shared->mutex);
    return m_shared->isOpen;
}

bool SshVault::IsUnlocked() const {
    const std::scoped_lock lock(m_shared->mutex);
    return !m_shared->passphrases.empty() && NowSeconds() < m_shared->expires;
}

int64_t SshVault::Expires() const {
    const std::scoped_lock lock(m_shared->mutex);
    return (!m_shared->passphrases.empty() && NowSeconds() < m_shared->expires) ? m_shared->expires : 0;
}

bool SshVault::IsAsking() const {
    return m_question != nullptr;
}

std::string SshVault::State() const {
    const std::scoped_lock lock(m_shared->mutex);
    return std::format("\"open\":{},\"unlocked\":{},\"asking\":{}",
                       m_shared->isOpen ? "true" : "false",
                       !m_shared->passphrases.empty() ? "true" : "false",
                       m_question ? "true" : "false");
}

bool SshVault::Send() {
    if (!m_question || !m_typed) return true;
    const std::string passphrase(m_typed->data());
    if (m_question->key.empty() || passphrase.empty()) {
        m_problem = "Choose a key and enter its passphrase";
        return false;
    }
    const std::scoped_lock lock(m_shared->mutex);
    if (m_shared->keygen.empty()) return true;
    const std::string key = m_question->key;
    const fs::path keygen = m_shared->keygen;
    m_checking.Start([keygen, key, passphrase]() {
        const ProgramResult result = RunProgram(keygen, {"-y", "-P", passphrase, "-f", key}, {}, {});
        return result.started && result.code == 0;
    });
    return false;
}

void SshVault::Answer(bool isSent) {
    if (isSent && m_question && m_typed && m_typed->at(0) != '\0') {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->passphrases[m_question->key] = std::string(m_typed->data());
        m_shared->expires = NowSeconds() + kLifetimeSeconds;
        m_shared->SaveSealed();
    }
    Finish();
}

void SshVault::Finish() {
    if (m_field) WipeField(m_field);
    if (m_typed) ::explicit_bzero(m_typed->data(), m_typed->size());
    m_question.reset();
    m_problem.clear();
    m_field = 0;
    m_takesFocus = false;
}

void SshVault::DrawQuestion(App& /*app*/) {
    if (!m_question) return;
    if (auto checked = m_checking.Take()) {
        if (*checked) {
            Answer(true);
            return;
        }
        m_problem = "Wrong passphrase for this key";
    }

    ImGui::OpenPopup("Unlock SSH key");
    if (ImGui::BeginPopupModal("Unlock SSH key", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", m_question->prompt.c_str());
        if (!m_keys.empty()) {
            const std::string preview = m_chosen < m_keys.size() ? PathText(m_keys[m_chosen].filename()) : "";
            if (BeginSelect("Key", preview.c_str())) {
                for (size_t i = 0; i < m_keys.size(); ++i) {
                    if (ImGui::Selectable(PathText(m_keys[i].filename()).c_str(), i == m_chosen)) {
                        m_chosen = i;
                        m_question->key = PathText(m_keys[i]);
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::TextDisabled("No private SSH keys found in ~/.ssh");
        }
        if (m_takesFocus) {
            ImGui::SetKeyboardFocusHere();
            m_takesFocus = false;
        }
        const bool enter = ImGui::InputText("Passphrase", m_typed->data(), m_typed->size(),
                                            ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
        m_field = ImGui::GetItemID();
        if (!m_problem.empty()) ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.45f, 1.0f), "%s", m_problem.c_str());
        if ((ImGui::Button("Unlock") || enter) && !m_checking.IsWorking()) {
            if (Send()) Answer(true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) Answer(false);
        ImGui::EndPopup();
    }
}

} // namespace next

#endif
