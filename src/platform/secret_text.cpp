#include "platform/secret_text.h"
#include <cstring>
#include <windows.h>

#include <bcrypt.h>
#include <dpapi.h>

namespace next {

void WipeMemory(void* data, size_t size) { SecureZeroMemory(data, size); }

Wiped::~Wiped() { SecureZeroMemory(text.data(), text.capacity()); }

SecretText::SecretText(std::string_view text) : m_size(text.size()), m_data((text.size() / CRYPTPROTECTMEMORY_BLOCK_SIZE + 1) * CRYPTPROTECTMEMORY_BLOCK_SIZE) {
    std::memcpy(m_data.data(), text.data(), text.size());
    m_isSafe = CryptProtectMemory(m_data.data(), static_cast<DWORD>(m_data.size()), CRYPTPROTECTMEMORY_SAME_PROCESS);
    if (!m_isSafe) SecureZeroMemory(m_data.data(), m_data.size()); // never kept in the clear
}

SecretText::~SecretText() { SecureZeroMemory(m_data.data(), m_data.size()); }

void SecretText::AppendTo(Wiped& to) const {
    std::vector<unsigned char> open = m_data;
    if (m_isSafe && CryptUnprotectMemory(open.data(), static_cast<DWORD>(open.size()), CRYPTPROTECTMEMORY_SAME_PROCESS)) to.text.append(reinterpret_cast<const char*>(open.data()), m_size);
    SecureZeroMemory(open.data(), open.size());
}

std::string Seal(Wiped& text) {
    DATA_BLOB open{static_cast<DWORD>(text.text.size()), reinterpret_cast<BYTE*>(text.text.data())}, closed{};
    if (!CryptProtectData(&open, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &closed)) return "";
    std::string sealed(reinterpret_cast<const char*>(closed.pbData), closed.cbData);
    LocalFree(closed.pbData);
    return sealed;
}

bool Unseal(std::string sealed, Wiped& text) {
    DATA_BLOB closed{static_cast<DWORD>(sealed.size()), reinterpret_cast<BYTE*>(sealed.data())}, open{};
    if (!CryptUnprotectData(&closed, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &open)) return false;
    text.text.assign(reinterpret_cast<const char*>(open.pbData), open.cbData);
    SecureZeroMemory(open.pbData, open.cbData);
    LocalFree(open.pbData);
    return true;
}

std::string RandomHex(size_t bytes) {
    std::string random(bytes, '\0');
    if (BCryptGenRandom(nullptr, reinterpret_cast<unsigned char*>(random.data()), static_cast<ULONG>(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return "";
    return HexOf(random);
}

std::string HexOf(std::string_view bytes) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string hex;
    for (const char byte : bytes) hex += kDigits[static_cast<unsigned char>(byte) >> 4], hex += kDigits[static_cast<unsigned char>(byte) & 15];
    return hex;
}

std::optional<std::string> FromHex(std::string_view hex) {
    const auto digit = [](char letter) { return letter >= '0' && letter <= '9' ? letter - '0' : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10 : -1; };
    std::string bytes;
    if (hex.size() % 2) return std::nullopt;
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int high = digit(hex[i]), low = digit(hex[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        bytes += static_cast<char>(high * 16 + low);
    }
    return bytes;
}

} // namespace next
