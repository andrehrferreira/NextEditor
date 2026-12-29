#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Passphrases and keys: how they are kept in memory and in a file.
namespace next {

/// Clears memory, also when the compiler sees that nobody reads it after.
void WipeMemory(void* data, size_t size);

/// Text that is cleared from memory when it goes away.
struct Wiped {
    Wiped() = default;
    Wiped(const Wiped&) = delete;
    Wiped& operator=(const Wiped&) = delete;
    ~Wiped();

    std::string text;
};

/// A passphrase or a key in memory that Windows encrypts for this process only.
class SecretText {
public:
    explicit SecretText(std::string_view text);
    SecretText(const SecretText&) = delete;
    SecretText& operator=(const SecretText&) = delete;
    ~SecretText();

    /// Windows could encrypt it. If not, nothing is kept.
    bool IsSafe() const { return m_isSafe; }
    size_t Size() const { return m_size; }
    /// Appends it to a text that has room for it, so that no copy is left behind.
    void AppendTo(Wiped& to) const;

private:
    size_t m_size;
    std::vector<unsigned char> m_data;
    bool m_isSafe = false;
};

/// Encrypts with the key that Windows has for this user, which no other user can use. Empty when Windows cannot.
std::string Seal(Wiped& text);
/// Returns false when the text was not encrypted for this user, or was changed after.
bool Unseal(std::string sealed, Wiped& text);

/// This many bytes that nobody can guess, as letters. Empty when the system has none.
std::string RandomHex(size_t bytes);

/// The bytes of a sealed text as letters, for a message in JSON, and back. Nothing when it is not that.
std::string HexOf(std::string_view bytes);
std::optional<std::string> FromHex(std::string_view hex);

} // namespace next
