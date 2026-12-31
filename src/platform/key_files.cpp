#include "platform/key_files.h"
#include <regex>

namespace next {

bool IsKeyFile(const std::string& path) {
    static const std::regex rule(R"((^|[\\/])(\.env(rc)?(?![._-](example|sample|template|dist)$)([._-][^\\/]*)?|[^\\/]*\.(env|pem|key|pfx|p12|ppk|jks|keystore|kdbx?|ovpn)|id_(rsa|dsa|ecdsa|ed25519)(_sk)?|\.(npmrc|pypirc|netrc|pgpass|git-credentials|htpasswd)|_netrc|)"
                                 R"(\.?credentials?(\.\w+)?|secrets?\.(json|ya?ml|toml)|(auth|tokens?)\.json|client_secret[^\\/]*\.json|service[-_]?account[^\\/]*\.json|login data|cookies|local state|key4\.db|logins\.json|wallet\.dat)$|[\\/]\.(ssh|aws|gnupg|azure|kube|docker)[\\/])",
                                 std::regex::icase);
    return std::regex_search(path, rule);
}

} // namespace next
