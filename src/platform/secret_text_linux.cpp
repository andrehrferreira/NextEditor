#include "platform/secret_text.h"
#include <cstring>
#include <unistd.h>

// Linux has no key of the person that encrypts a text without a password, as Windows has. So nothing is sealed yet, and the parts of
// the editor that would keep a key are not there: the vault of SSH, and the other models.

namespace next {

void WipeMemory(void* data, size_t size) { explicit_bzero(data, size); }

Wiped::~Wiped() { explicit_bzero(text.data(), text.capacity()); }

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
