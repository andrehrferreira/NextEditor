#if !defined(_WIN32)

#include "platform/secret_text.h"
#include <cstring>
#include <libsecret/secret.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <vector>

namespace next {
namespace {

const SecretSchema* MasterKeySchema() {
    static const SecretSchema schema = {
        "com.nexteditor.master-key",
        SECRET_SCHEMA_NONE,
        {
            {"application", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    return &schema;
}

bool GetOrCreateMasterKey(std::vector<unsigned char>& key) {
    key.resize(32);
    GError* error = nullptr;
    gchar* stored = secret_password_lookup_sync(MasterKeySchema(), nullptr, &error, "application", "NextEditor", nullptr);
    if (error) {
        g_error_free(error);
        error = nullptr;
    }
    if (stored) {
        const auto decoded = FromHex(stored);
        secret_password_free(stored);
        if (decoded && decoded->size() == 32) {
            std::memcpy(key.data(), decoded->data(), 32);
            return true;
        }
    }
    if (RAND_bytes(key.data(), 32) != 1) return false;
    const std::string hex = HexOf({reinterpret_cast<const char*>(key.data()), 32});
    secret_password_store_sync(MasterKeySchema(), SECRET_COLLECTION_DEFAULT, "NextEditor Master Key", hex.c_str(), nullptr, &error, "application", "NextEditor", nullptr);
    if (error) {
        g_error_free(error);
        return false;
    }
    return true;
}

constexpr size_t kIvSize = 12;
constexpr size_t kTagSize = 16;

} // namespace

Wiped::~Wiped() {
    if (!text.empty()) ::explicit_bzero(text.data(), text.size());
}

SecretText::SecretText(std::string_view text) : m_size(text.size()), m_data(text.begin(), text.end()), m_isSafe(true) {}

SecretText::~SecretText() {
    if (!m_data.empty()) ::explicit_bzero(m_data.data(), m_data.size());
}

void SecretText::AppendTo(Wiped& to) const {
    to.text.append(reinterpret_cast<const char*>(m_data.data()), m_data.size());
}

bool IsSameSecret(std::string_view one, std::string_view other) {
    if (one.size() != other.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < one.size(); ++i) diff |= static_cast<unsigned char>(one[i] ^ other[i]);
    return diff == 0;
}

std::string Seal(Wiped& text) {
    std::vector<unsigned char> key;
    if (!GetOrCreateMasterKey(key)) return {};
    unsigned char iv[kIvSize]{};
    if (RAND_bytes(iv, kIvSize) != 1) return {};

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return {};
    std::string out(kIvSize + text.text.size() + kTagSize, '\0');
    std::memcpy(out.data(), iv, kIvSize);

    int len = 0;
    bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
              EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kIvSize, nullptr) == 1 &&
              EVP_EncryptInit_ex(ctx, nullptr, nullptr, key.data(), iv) == 1 &&
              EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char*>(out.data() + kIvSize), &len,
                                reinterpret_cast<const unsigned char*>(text.text.data()), static_cast<int>(text.text.size())) == 1 &&
              EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char*>(out.data() + kIvSize + len), &len) == 1 &&
              EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, kTagSize, out.data() + kIvSize + text.text.size()) == 1;
    EVP_CIPHER_CTX_free(ctx);
    ::explicit_bzero(key.data(), key.size());
    return ok ? out : std::string{};
}

bool Unseal(std::string sealed, Wiped& text) {
    if (sealed.size() < kIvSize + kTagSize) return false;
    std::vector<unsigned char> key;
    if (!GetOrCreateMasterKey(key)) return false;

    const size_t cipherLen = sealed.size() - kIvSize - kTagSize;
    const auto* iv = reinterpret_cast<const unsigned char*>(sealed.data());
    const auto* cipher = reinterpret_cast<const unsigned char*>(sealed.data() + kIvSize);
    auto* tag = reinterpret_cast<unsigned char*>(sealed.data() + kIvSize + cipherLen);

    text.text.assign(cipherLen, '\0');
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    int len = 0, finLen = 0;
    const bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
                    EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kIvSize, nullptr) == 1 &&
                    EVP_DecryptInit_ex(ctx, nullptr, nullptr, key.data(), iv) == 1 &&
                    EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char*>(text.text.data()), &len, cipher, static_cast<int>(cipherLen)) == 1 &&
                    EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, kTagSize, tag) == 1 &&
                    EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char*>(text.text.data() + len), &finLen) == 1;
    EVP_CIPHER_CTX_free(ctx);
    ::explicit_bzero(key.data(), key.size());
    if (!ok) {
        if (!text.text.empty()) ::explicit_bzero(text.text.data(), text.text.size());
        text.text.clear();
    }
    return ok;
}

std::string HexOf(std::string_view bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char b : bytes) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

std::optional<std::string> FromHex(std::string_view hex) {
    if (hex.size() % 2 != 0) return std::nullopt;
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    std::string out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = digit(hex[i]), lo = digit(hex[i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

} // namespace next

#endif
