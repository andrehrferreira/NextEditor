#include "platform/secret_text.h"
#include <cstring>
#include <unistd.h>

// Linux has no key of the person that encrypts a text without a password, as Windows has. So nothing is sealed yet, and the parts of
// the editor that would keep a key are not there: the vault of SSH, and the other models. In memory a key is as it is, and is cleared
// when it goes away.

namespace next {

void WipeMemory(void* data, size_t size) { explicit_bzero(data, size); }

Wiped::~Wiped() { explicit_bzero(text.data(), text.capacity()); }

SecretText::SecretText(std::string_view text) : m_size(text.size()), m_data(text.begin(), text.end()), m_isSafe(true) {}
SecretText::~SecretText() { WipeMemory(m_data.data(), m_data.size()); }
void SecretText::AppendTo(Wiped& to) const { to.text.append(m_data.begin(), m_data.end()); }

std::string Seal(Wiped&) { return ""; }

std::string RandomHex(size_t bytes) {
    std::string random(bytes, '\0');
    return getentropy(random.data(), random.size()) == 0 ? HexOf(random) : "";
}

std::string HexOf(std::string_view bytes) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string hex;
    for (const char byte : bytes) hex += kDigits[static_cast<unsigned char>(byte) >> 4], hex += kDigits[static_cast<unsigned char>(byte) & 15];
    return hex;
}

} // namespace next
