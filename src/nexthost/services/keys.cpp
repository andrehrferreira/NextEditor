#include "nexthost/services/keys.h"
#include "platform/files.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <utility>

namespace next::services {
namespace {

namespace fs = std::filesystem;

constexpr size_t kShortest = 8, kLongest = 4096;
constexpr unsigned long kLongestTurn = 2000; // milliseconds
constexpr int kTries = 10;
constexpr std::chrono::milliseconds kBetweenTries{20};

/// The first line of the file. Another one is of a newer editor.
constexpr std::string_view kForm = "keys 1";

std::string_view TakeLine(std::string_view& text) {
    const size_t end = std::min(text.find('\n'), text.size());
    const std::string_view line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return line;
}

/// The time of the file, nothing when there is none. `problem` when that cannot be said now.
std::optional<fs::file_time_type> TimeOf(const fs::path& file, std::error_code& problem) {
    const fs::file_time_type written = fs::last_write_time(file, problem);
    if (!problem) return written;
    if (problem == std::errc::no_such_file_or_directory) problem.clear();
    return std::nullopt;
}

bool IsSame(const SecretText& one, const SecretText& other) {
    if (one.Size() != other.Size()) return false;
    Wiped first, second;
    first.text.reserve(one.Size()), second.text.reserve(other.Size());
    one.AppendTo(first), other.AppendTo(second);
    return first.text == second.text;
}

} // namespace

std::vector<std::string> KeyBook::Look(unsigned long wait) {
    std::error_code problem;
    if (const auto written = TimeOf(m_file, problem); problem || written != m_written)
        if (const FileTurn turn(m_file, wait); turn.IsMine() && !Load()) m_problem = "The file of the keys cannot be read at this moment, so it is tried again";
    return std::exchange(m_changed, {});
}

bool KeyBook::Load() {
    std::error_code problem;
    const std::optional<fs::file_time_type> written = TimeOf(m_file, problem);
    if (problem) return false;
    Secrets keys;
    if (written) {
        const std::string sealed = ReadFile(m_file);
        // One that another program holds reads as empty or cut, and says nothing about the keys in it.
        if (const uintmax_t size = fs::file_size(m_file, problem); problem || sealed.size() != size) return false;
        Wiped text;
        std::string_view rest;
        if (Unseal(sealed, text)) rest = text.text;
        if (TakeLine(rest) != kForm) {
            m_isBroken = true, m_written = written;
            m_problem = "The file of the keys cannot be opened, so they have to be typed again";
            return true; // the keys in memory stay
        }
        while (!rest.empty()) {
            const std::string service(TakeLine(rest));
            const auto key = std::make_shared<const SecretText>(TakeLine(rest));
            if (!key->IsSafe()) return false; // left out here, the next change would take it out of the file
            if (key->Size()) keys[service] = key;
        }
    }
    for (const auto& [service, key] : keys)
        if (const auto before = m_keys.find(service); before == m_keys.end() || !IsSame(*before->second, *key)) m_changed.push_back(service);
    for (const auto& [service, key] : m_keys)
        if (!keys.contains(service)) m_changed.push_back(service);
    m_keys = std::move(keys), m_written = written, m_isBroken = false;
    m_problem.clear();
    return true;
}

void KeyBook::Change(const std::function<void(Secrets&)>& change) {
    const FileTurn turn(m_file, kLongestTurn);
    if (!turn.IsMine()) throw std::runtime_error("Another window is writing the keys, so nothing was changed. Try again");
    for (int tries = 1; !Load(); ++tries) {
        if (tries == kTries) throw std::runtime_error("The file of the keys cannot be read at this moment, so nothing was changed. Try again");
        std::this_thread::sleep_for(kBetweenTries); // such as an antivirus that looks at it
    }
    Secrets keys = m_keys;
    change(keys);
    Write(keys);
    m_keys = std::move(keys);
}

void KeyBook::Set(const std::string& service, const std::string& sealed) {
    Wiped text;
    const std::optional<std::string> bytes = FromHex(sealed);
    if (!bytes || !Unseal(*bytes, text)) throw std::runtime_error("That key was not sealed by a window of this user");
    const std::string_view key = text.text;
    if (std::ranges::any_of(key, [](unsigned char letter) { return letter <= ' ' || letter >= 0x7F; })) throw std::runtime_error("A key has only letters, numbers and signs, without a space");
    if (key.size() < kShortest || key.size() > kLongest) throw std::runtime_error("That is too short or too long for a key");
    const auto kept = std::make_shared<const SecretText>(key);
    if (!kept->IsSafe()) throw std::runtime_error("Windows could not encrypt the key in memory, so it was not kept");
    Change([&](Secrets& keys) { keys[service] = kept; });
}

void KeyBook::Forget(const std::string& service) {
    Change([&](Secrets& keys) { keys.erase(service); });
}

WebKeys KeyBook::For(const Service& service) const {
    WebKeys keys{.addresses = service.addresses};
    if (const auto key = m_keys.find(service.id); key != m_keys.end()) keys.keys[kKeyName] = key->second;
    return keys;
}

void KeyBook::Write(const Secrets& keys) {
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
    const std::string sealed = Seal(text);
    if (sealed.empty()) throw std::runtime_error("The keys could not be written: Windows did not encrypt them");
    std::error_code wrong;
    if (m_isBroken && !fs::copy_file(m_file, fs::path(m_file).replace_extension(".old.dat"), fs::copy_options::overwrite_existing, wrong)) throw std::runtime_error("The old file of the keys could not be put aside, so nothing was changed. Try again");
    if (const std::string problem = WriteWhole(m_file, sealed); !problem.empty()) throw std::runtime_error("The keys could not be written: " + problem);
    m_isBroken = false, m_problem.clear();
    // Windows counts the time in steps, so two writes one after the other can have the same one, and a Look would miss the second.
    std::optional<fs::file_time_type> written = TimeOf(m_file, wrong);
    if (written && m_written && *written <= *m_written) fs::last_write_time(m_file, *(written = *m_written + std::chrono::milliseconds(1)), wrong);
    if (!wrong) m_written = written; // if not, the next Look reads what was written here
}

} // namespace next::services
