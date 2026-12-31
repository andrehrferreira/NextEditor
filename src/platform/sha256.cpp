#include "platform/sha256.h"
#include <array>
#include <fstream>
#include <vector>
#include <windows.h>

#include <bcrypt.h>

namespace next {
namespace {

std::string HexOf(const std::array<unsigned char, 32>& hash) {
    std::string text;
    for (const unsigned char byte : hash) text += "0123456789abcdef"[byte >> 4], text += "0123456789abcdef"[byte & 15];
    return text;
}

} // namespace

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
    return isGood ? HexOf(result) : "";
}

std::string HashOfText(std::string_view text) {
    std::array<unsigned char, 32> hash{};
    std::string given(text); // the function does not take what is const
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<unsigned char*>(given.data()), static_cast<ULONG>(given.size()), hash.data(), static_cast<ULONG>(hash.size()));
    return HexOf(hash);
}

} // namespace next
