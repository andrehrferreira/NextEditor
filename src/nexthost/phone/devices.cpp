#include "nexthost/phone/devices.h"
#include "agent/claude_link.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/secret_text.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <windows.h>

#include <bcrypt.h>

namespace next {
namespace {

constexpr int64_t kCodeLasts = 600, kSeenEvery = 300; // seconds
/// A code has 8 digits, so this many tries find none.
constexpr int kMostWrong = 5;
constexpr size_t kDigits = 8, kMostDevices = 20, kLongestName = 60;

std::string Hex(std::span<const unsigned char> bytes) {
    std::string text;
    for (const unsigned char byte : bytes) text += "0123456789abcdef"[byte >> 4], text += "0123456789abcdef"[byte & 15];
    return text;
}

/// Bytes that nobody can guess, in hexadecimal. Empty when Windows gives none.
template <size_t kSize>
std::string Chance() {
    std::array<unsigned char, kSize> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
    return Hex(random);
}

std::string ProofOf(std::string token) {
    std::array<unsigned char, 32> hash{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<unsigned char*>(token.data()), static_cast<ULONG>(token.size()), hash.data(), static_cast<ULONG>(hash.size())) != 0) return {};
    return Hex(hash);
}

} // namespace

void PhoneDevices::Open(const std::filesystem::path& file) {
    m_file = file;
    const Json kept = Json::parse(ReadFile(file), nullptr, false);
    for (const Json& each : PartOf(kept, "devices")) {
        PhoneDevice device{TextOf(each, "id"), TextOf(each, "name"), TextOf(each, "login"), TextOf(each, "proof"), static_cast<int64_t>(NumberOf(each, "paired")), static_cast<int64_t>(NumberOf(each, "seen"))};
        if (!device.id.empty() && !device.proof.empty()) m_devices.push_back(std::move(device));
    }
}

void PhoneDevices::Write() {
    Json devices = Json::array();
    for (const PhoneDevice& each : m_devices) devices.push_back({{"id", each.id}, {"name", each.name}, {"login", each.login}, {"proof", each.proof}, {"paired", each.paired}, {"seen", each.seen}});
    std::error_code failed;
    std::filesystem::create_directories(m_file.parent_path(), failed);
    m_problem = WriteWhole(m_file, Json{{"devices", devices}}.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n");
}

std::string PhoneDevices::NewCode() {
    m_code.clear(), m_wrong = 0;
    while (m_code.size() < kDigits) {
        unsigned char byte = 0;
        if (BCryptGenRandom(nullptr, &byte, 1, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return m_code = {};
        if (byte < 250) m_code += static_cast<char>('0' + byte % 10); // or the first digits would come more often
    }
    m_codeEnds = Now() + kCodeLasts;
    return m_code;
}

std::string PhoneDevices::Code() const { return Now() < m_codeEnds ? m_code : ""; }
int64_t PhoneDevices::CodeLeft() const { return Code().empty() ? 0 : m_codeEnds - Now(); }

void PhoneDevices::TakeCode(const std::string& code) {
    const std::string now = Code();
    if (now.empty()) throw std::runtime_error("No code counts now. Make one in the editor, with the command Phone: Connect");
    std::string digits;
    std::ranges::copy_if(code, std::back_inserter(digits), [](char letter) { return letter >= '0' && letter <= '9'; });
    if (!IsSameSecret(digits, now)) {
        if (++m_wrong >= kMostWrong) m_code.clear();
        throw std::runtime_error(m_code.empty() ? "Wrong too often, so that code ended. Make a new one in the editor" : "That is not the code that the editor shows");
    }
    m_code.clear();
}

std::string PhoneDevices::Add(const std::string& name, const std::string& login) {
    if (m_devices.size() >= kMostDevices) throw std::runtime_error("Too many phones are connected. Take one away in the editor first");
    const std::string token = Chance<32>(), id = Chance<8>(), proof = ProofOf(token);
    if (token.empty() || id.empty() || proof.empty()) throw std::runtime_error("Windows could not make a token. Try again");
    m_devices.push_back({id, name.substr(0, kLongestName), login, proof, Now(), Now()});
    Write();
    if (!m_problem.empty()) {
        m_devices.pop_back();
        throw std::runtime_error("This phone could not be kept: " + m_problem);
    }
    return token;
}

const PhoneDevice* PhoneDevices::Find(const std::string& token, const std::string& login) {
    if (token.empty()) return nullptr;
    const std::string proof = ProofOf(token);
    const auto found = std::ranges::find_if(m_devices, [&](const PhoneDevice& each) { return !proof.empty() && IsSameSecret(each.proof, proof) && each.login == login; });
    if (found == m_devices.end()) return nullptr;
    if (Now() - found->seen > kSeenEvery) found->seen = Now(), Write();
    return &*found;
}

void PhoneDevices::Forget(const std::string& id) {
    if (std::erase_if(m_devices, [&](const PhoneDevice& each) { return each.id == id; })) Write();
}

} // namespace next
