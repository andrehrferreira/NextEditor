#include "platform/sha256.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>

namespace next {
namespace {

constexpr size_t kBlock = 64;
constexpr uint32_t kRounds[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

/// @ref NIST FIPS 180-4
class Sha256 {
public:
    void Add(std::string_view text) {
        m_size += text.size();
        m_rest += text;
        const size_t whole = m_rest.size() / kBlock * kBlock;
        for (size_t block = 0; block < whole; block += kBlock) Take(block);
        m_rest.erase(0, whole);
    }

    /// As 64 letters of hexadecimal.
    std::string End() {
        const uint64_t bits = m_size * 8;
        std::string last = "\x80";
        last.append((2 * kBlock - 9 - m_rest.size()) % kBlock, '\0');
        for (int i = 7; i >= 0; --i) last += static_cast<char>(bits >> (i * 8));
        Add(last);
        std::string hex;
        for (const uint32_t word : m_state)
            for (int shift = 28; shift >= 0; shift -= 4) hex += "0123456789abcdef"[word >> shift & 15];
        return hex;
    }

private:
    void Take(size_t block) {
        uint32_t words[64];
        for (size_t i = 0; i < 16; ++i) {
            words[i] = 0;
            for (size_t byte = 0; byte < 4; ++byte) words[i] = words[i] << 8 | static_cast<unsigned char>(m_rest[block + i * 4 + byte]);
        }
        for (size_t i = 16; i < 64; ++i)
            words[i] = words[i - 16] + (std::rotr(words[i - 15], 7) ^ std::rotr(words[i - 15], 18) ^ (words[i - 15] >> 3)) + words[i - 7] + (std::rotr(words[i - 2], 17) ^ std::rotr(words[i - 2], 19) ^ (words[i - 2] >> 10));
        auto [a, b, c, d, e, f, g, h] = m_state;
        for (size_t i = 0; i < 64; ++i) {
            const uint32_t one = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRounds[i] + words[i];
            const uint32_t two = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + one, d = c, c = b, b = a, a = one + two;
        }
        const std::array<uint32_t, 8> added = {a, b, c, d, e, f, g, h};
        for (size_t i = 0; i < 8; ++i) m_state[i] += added[i];
    }

    std::array<uint32_t, 8> m_state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    /// What is not a whole block yet.
    std::string m_rest;
    uint64_t m_size = 0;
};

} // namespace

std::string HashOfFile(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return {};
    Sha256 hash;
    std::string room(1024 * 1024, '\0');
    while (stream) {
        stream.read(room.data(), static_cast<std::streamsize>(room.size()));
        hash.Add(std::string_view(room).substr(0, static_cast<size_t>(stream.gcount())));
    }
    return stream.eof() ? hash.End() : "";
}

std::string HashOfText(std::string_view text) {
    Sha256 hash;
    hash.Add(text);
    return hash.End();
}

} // namespace next
