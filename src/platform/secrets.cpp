#include "platform/secrets.h"
#include <algorithm>
#include <array>
#include <cctype>

namespace next {
namespace {

constexpr std::string_view kHidden = "***";
constexpr std::size_t kShortestRandom = 20, kShortestKey = 8;

bool IsAny(char letter, std::string_view of) { return of.contains(letter); }
bool IsLetterOrDigit(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) != 0; }
bool IsOfName(char letter) { return IsLetterOrDigit(letter) || letter == '_' || letter == '-'; }
bool IsOfKey(char letter) { return IsOfName(letter) || IsAny(letter, ".+=~"); }
bool IsQuote(char letter) { return IsAny(letter, "\"'`"); }

std::string Lower(std::string_view text) {
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return lower;
}

template <typename Accept>
std::size_t EndOf(std::string_view text, std::size_t at, Accept accept) {
    while (at < text.size() && accept(text[at])) ++at;
    return at;
}

/// The value after this name is a secret. The name is in small letters.
bool IsSecretName(const std::string& name) {
    constexpr std::array<std::string_view, 14> kParts{"password", "passwd", "passphrase", "secret", "token", "apikey", "accesskey", "privatekey", "credential", "cookie", "authorization", "connectionstring", "securestring", "bearer"};
    constexpr std::array<std::string_view, 7> kWhole{"auth", "pwd", "pass", "pw", "sig", "signature", "_authtoken"};
    if (name.ends_with("tokens")) return false; // a number of them, such as max_tokens
    return std::ranges::any_of(kParts, [&](std::string_view part) { return name.contains(part); }) || std::ranges::contains(kWhole, std::string_view(name)) || name.ends_with("_key") || name.ends_with("-key") || name.ends_with("_pass");
}

/// How the keys of known services begin.
bool BeginsAsKey(std::string_view text) {
    constexpr std::array<std::string_view, 22> kStarts{"sk-", "sk_", "pk_live", "rk_live", "ghp_", "gho_", "ghu_", "ghs_", "ghr_", "github_pat_", "glpat-", "xoxa-", "xoxb-", "xoxp-", "xoxr-", "xoxs-", "AKIA", "ASIA", "AIza", "hf_", "npm_", "eyJ"};
    const auto start = std::ranges::find_if(kStarts, [&](std::string_view each) { return text.starts_with(each); });
    return start != kStarts.end() && EndOf(text, start->size(), IsOfName) >= start->size() + kShortestKey;
}

/// Letters that nobody would type, such as those of a key in base 64. The number of a commit and the id of a session have no
/// capital letters, so they stay.
bool IsRandom(std::string_view word) {
    const auto count = [&](auto is) { return std::ranges::count_if(word, [&](unsigned char letter) { return is(letter) != 0; }); };
    constexpr int kOfEach = 3;
    return word.size() >= kShortestRandom && count(isupper) >= kOfEach && count(islower) >= kOfEach && count(isdigit) >= 2;
}

class Hider {
public:
    explicit Hider(std::string_view text) : m_text(text), m_takesPassword(text.contains("mysql") || text.contains("sshpass") || text.contains("plink")) {}

    std::string Run() {
        while (m_at < m_text.size()) {
            const bool isStart = m_at == 0 || !IsLetterOrDigit(m_text[m_at - 1]);
            if (isStart && (HidePrivateKey() || HideKey() || HideNamed())) continue;
            if (m_text.substr(m_at).starts_with("://") && HideUser()) continue;
            m_result += m_text[m_at++];
        }
        return std::move(m_result);
    }

private:
    void Copy(std::size_t to) { m_result += m_text.substr(m_at, to - m_at), m_at = to; }
    bool Hide(std::size_t to) {
        m_result += kHidden, m_at = to;
        return true;
    }

    bool HidePrivateKey() {
        const std::string_view rest = m_text.substr(m_at);
        if (!rest.starts_with("-----BEGIN ") || !rest.substr(0, rest.find('\n')).contains("PRIVATE KEY")) return false;
        const std::size_t end = rest.find("-----END ");
        return Hide(end == std::string_view::npos ? m_text.size() : m_at + end);
    }

    /// A word that is a key by itself.
    bool HideKey() {
        const std::size_t word = EndOf(m_text, m_at, IsLetterOrDigit);
        if (!BeginsAsKey(m_text.substr(m_at)) && !IsRandom(m_text.substr(m_at, word - m_at))) return false;
        return Hide(EndOf(m_text, m_at, IsOfKey));
    }

    /// "https://anna:blue42@example.com"
    bool HideUser() {
        const std::size_t start = m_at + 3, end = EndOf(m_text, start, [](char letter) { return !IsQuote(letter) && !IsAny(letter, "@/ \t\r\n"); });
        if (end >= m_text.size() || m_text[end] != '@') return false;
        Copy(start);
        return Hide(end);
    }

    /// "TOKEN=...", "token": "...", --token ..., Authorization: Bearer ...
    bool HideNamed() {
        const std::size_t end = EndOf(m_text, m_at, IsOfName);
        if (end == m_at || m_text[m_at] == '-') return false;
        const std::string_view name = m_text.substr(m_at, end - m_at);
        const std::string lower = Lower(name);
        const bool isOption = m_at > 0 && m_text[m_at - 1] == '-';
        const bool isUser = isOption && (lower == "u" || lower == "user");
        if (m_takesPassword && isOption && lower.starts_with("p") && !lower.starts_with("port") && lower.size() > 2) return Copy(m_at + 1), Hide(EndOf(m_text, end, [](char letter) { return !IsAny(letter, " \t\r\n"); }));
        if (!isUser && !IsSecretName(lower) && !(m_takesPassword && isOption && lower == "p")) return false;

        const auto isSpace = [](char letter) { return letter == ' ' || letter == '\t'; };
        const auto isAround = [](char letter) { return IsQuote(letter) || letter == '\\'; };
        std::size_t at = EndOf(m_text, EndOf(m_text, end, isAround), isSpace);
        const std::size_t value = EndOf(m_text, at, [](char letter) { return IsAny(letter, "=:>"); });
        // Only a space is between an option and its value, and also between a variable and its value for setx.
        const bool isVariable = std::ranges::none_of(name, [](unsigned char letter) { return std::islower(letter) != 0; });
        if (value == at && (at == end || !(isOption || isVariable || lower == "bearer" || lower.contains("securestring")))) return false;
        at = EndOf(m_text, value, isSpace);
        const std::size_t quoted = EndOf(m_text, at, isAround);
        const char quote = quoted > at && IsQuote(m_text[quoted - 1]) ? m_text[quoted - 1] : '\0';
        at = quoted;
        const bool isWhole = lower.contains("cookie") || lower.contains("authorization"); // more than one word
        const std::size_t stop = EndOf(m_text, at, [&](char letter) {
            if (letter == '\n' || letter == '\r') return false;
            return quote ? letter != quote : !IsQuote(letter) && (isWhole || !IsAny(letter, " \t&;,|)}"));
        });
        if (stop == at) return false;
        if (isUser && !m_text.substr(at, stop - at).contains(':')) return false;
        Copy(at);
        return Hide(stop);
    }

    std::string_view m_text;
    std::size_t m_at = 0;
    std::string m_result;
    /// A program of the text takes the password after -p.
    bool m_takesPassword;
};

} // namespace

std::string HideSecrets(std::string_view text) { return Hider(text).Run(); }

bool HasKey(std::string_view text) {
    if (text.contains("PRIVATE KEY-----")) return true;
    for (std::size_t at = 0; at < text.size();) {
        if (!IsLetterOrDigit(text[at])) {
            ++at;
            continue;
        }
        const std::size_t end = EndOf(text, at, IsOfName);
        const std::string_view word = text.substr(at, end - at);
        if (BeginsAsKey(word) && std::ranges::any_of(word, [](unsigned char letter) { return std::isdigit(letter) != 0; })) return true;
        at = end;
    }
    return false;
}

} // namespace next
