#include "platform/file_hash.h"
#include <array>
#include <format>
#include <fstream>
#include <vector>
#include <windows.h>

#include <bcrypt.h>

namespace next {

std::string HashOfFile(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) != 0) return {};
    std::vector<char> room(1024 * 1024);
    bool isGood = true;
    while (isGood && stream) {
        stream.read(room.data(), static_cast<std::streamsize>(room.size()));
        if (stream.gcount() > 0) isGood = BCryptHashData(hash, reinterpret_cast<unsigned char*>(room.data()), static_cast<ULONG>(stream.gcount()), 0) == 0;
    }
    std::array<unsigned char, 32> result{};
    isGood = isGood && stream.eof() && BCryptFinishHash(hash, result.data(), static_cast<ULONG>(result.size()), 0) == 0;
    BCryptDestroyHash(hash);
    std::string text;
    if (isGood)
        for (const unsigned char byte : result) text += std::format("{:02x}", byte);
    return text;
}

} // namespace next
