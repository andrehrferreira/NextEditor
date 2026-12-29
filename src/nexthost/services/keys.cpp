#include "nexthost/services/keys.h"
#include "platform/files.h"
#include <algorithm>
#include <stdexcept>

namespace next::services {
namespace {

constexpr size_t kShortest = 8, kLongest = 4096;

/// The first line of the file. Another one is of a newer editor.
constexpr std::string_view kForm = "keys 1";

std::string_view TakeLine(std::string_view& text) {
    const size_t end = std::min(text.find('\n'), text.size());
    const std::string_view line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return line;
}

} // namespace

std::string KeyBook::Read(const std::filesystem::path& file) {
    m_file = file;
    std::error_code problem;
    if (!std::filesystem::exists(file, problem)) return {};
    Wiped text;
    std::string_view rest;
    if (Unseal(ReadFile(file), text)) rest = text.text;
    if (TakeLine(rest) != kForm) {
        std::filesystem::rename(file, std::filesystem::path(file).replace_extension(".old.dat"), problem);
        return "The file of the keys cannot be opened, so they have to be typed again";
    }
    while (!rest.empty()) {
        const std::string service(TakeLine(rest));
        if (auto key = std::make_shared<const SecretText>(TakeLine(rest)); key->IsSafe() && key->Size()) m_keys[service] = std::move(key);
    }
    return {};
}

void KeyBook::Set(const std::string& service, const std::string& sealed) {
    Wiped text;
    const std::optional<std::string> bytes = FromHex(sealed);
    if (!bytes || !Unseal(*bytes, text)) throw std::runtime_error("That key was not sealed by a window of this user");
    const std::string_view key = text.text;
    if (std::ranges::any_of(key, [](unsigned char letter) { return letter <= ' ' || letter >= 0x7F; })) throw std::runtime_error("A key has only letters, numbers and signs, without a space");
    if (key.size() < kShortest || key.size() > kLongest) throw std::runtime_error("That is too short or too long for a key");
    Secrets keys = m_keys;
    keys[service] = std::make_shared<const SecretText>(key);
    if (!keys[service]->IsSafe()) throw std::runtime_error("Windows could not encrypt the key in memory, so it was not kept");
    Write(keys);
    m_keys = std::move(keys);
}

void KeyBook::Forget(const std::string& service) {
    Secrets keys = m_keys;
    keys.erase(service);
    Write(keys);
    m_keys = std::move(keys);
}

WebKeys KeyBook::For(const Service& service) const {
    WebKeys keys{.addresses = service.addresses};
    if (const auto key = m_keys.find(service.id); key != m_keys.end()) keys.keys[kKeyName] = key->second;
    return keys;
}

void KeyBook::Write(const Secrets& keys) const {
    Wiped text;
    size_t size = kForm.size() + 1;
    for (const auto& [service, key] : keys) size += service.size() + key->Size() + 2;
    text.text.reserve(size); // it never moves to more room, which would leave a copy behind
    text.text.append(kForm) += '\n';
    for (const auto& [service, key] : keys) {
        text.text.append(service) += '\n';
        key->AppendTo(text);
        text.text += '\n';
    }
    const std::string sealed = Seal(text), problem = sealed.empty() ? "Windows did not encrypt them" : WriteWhole(m_file, sealed);
    if (!problem.empty()) throw std::runtime_error("The keys could not be written: " + problem);
}

} // namespace next::services
