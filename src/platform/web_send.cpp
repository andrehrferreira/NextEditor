#include "platform/web_send.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <optional>
#include <windows.h>

#include <winhttp.h>

namespace next {
namespace {

constexpr int kConnect = 15000, kSend = 120000; // milliseconds
constexpr std::string_view kHidden = "[key]";
/// The longest line of an answer that comes little by little.
constexpr size_t kMostHeld = 32u << 20;

struct CloseWeb {
    void operator()(void* handle) const { WinHttpCloseHandle(handle); }
};
using WebHandle = std::unique_ptr<void, CloseWeb>;

struct Parts {
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool isSafe = false;
};

/// An address taken apart, as the request will use it. Nothing for one with a name before the host, a way up or a letter that has no
/// place there, because two programs could read it in two ways.
std::optional<Parts> PartsOf(const std::string& address) {
    if (std::ranges::any_of(address, [](unsigned char letter) { return letter <= ' ' || letter >= 0x7F || letter == '\\' || letter == '@'; }) || address.contains("..") || address.contains("%2e") || address.contains("%2E")) return std::nullopt;
    const std::wstring wide(address.begin(), address.end());
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts) || !parts.dwHostNameLength || (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)) return std::nullopt;
    Parts known{std::wstring(parts.lpszHostName, parts.dwHostNameLength), std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) + std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength), parts.nPort, parts.nScheme == INTERNET_SCHEME_HTTPS};
    std::ranges::transform(known.host, known.host.begin(), [](wchar_t letter) { return letter < 0x80 ? static_cast<wchar_t>(std::tolower(static_cast<int>(letter))) : letter; });
    if (known.path.empty()) known.path = L"/";
    return known;
}

bool IsOwn(const Parts& parts) { return parts.host == L"localhost" || parts.host == L"127.0.0.1" || parts.host == L"[::1]"; }

std::string Named(DWORD problem) {
    switch (problem) {
    case ERROR_WINHTTP_CANNOT_CONNECT: return "Nothing answers at that address";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "The address was not found. Is the computer online?";
    case ERROR_WINHTTP_TIMEOUT: return "No answer in time";
    case ERROR_WINHTTP_SECURE_FAILURE: return "The certificate of the service is not good";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "The connection ended before the answer";
    default: return std::format("Windows error {}", problem);
    }
}

/// These come before the request does.
bool IsBeforeSending(DWORD problem) { return problem == ERROR_WINHTTP_CANNOT_CONNECT || problem == ERROR_WINHTTP_NAME_NOT_RESOLVED || problem == ERROR_WINHTTP_SECURE_FAILURE; }

/// The places of keys in a value: from, to and the name between the braces.
struct Place {
    size_t from, size;
    std::string name;
};
std::vector<Place> PlacesOf(const std::string& value) {
    std::vector<Place> places;
    for (size_t from = value.find('{'); from != std::string::npos; from = value.find('{', from + 1)) {
        const size_t end = value.find('}', from);
        if (end == std::string::npos) break;
        places.push_back({from, end - from + 1, value.substr(from + 1, end - from - 1)});
    }
    return places;
}

/// Adds the headers to a request, one by one, so that a key is open only here.
bool AddHeaders(void* web, const WebRequest& request, const WebKeys& keys) {
    for (const auto& [name, value] : request.headers) {
        if ((name + value).find_first_of("\r\n") != std::string::npos) return false;
        const std::vector<Place> places = PlacesOf(value);
        size_t size = name.size() + value.size() + 2;
        bool isWhole = true;
        for (const Place& place : places) {
            const auto key = keys.keys.find(place.name);
            if (key == keys.keys.end()) isWhole = false;
            else size += key->second->Size();
        }
        if (!isWhole) continue;
        Wiped line;
        line.text.reserve(size); // it never moves to more room, which would leave a copy behind
        line.text.append(name).append(": ");
        size_t at = 0;
        for (const Place& place : places) {
            line.text.append(value, at, place.from - at);
            keys.keys.at(place.name)->AppendTo(line);
            at = place.from + place.size;
        }
        line.text.append(value, at);
        std::vector<wchar_t> wide(line.text.begin(), line.text.end());
        const BOOL isAdded = WinHttpAddRequestHeaders(web, wide.data(), static_cast<DWORD>(wide.size()), WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        SecureZeroMemory(wide.data(), wide.size() * sizeof(wchar_t));
        if (!isAdded) return false;
    }
    return true;
}

void Replace(std::string& text, std::string_view what, std::string_view with) {
    if (what.empty()) return;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size())) text.replace(at, what.size(), with);
}

/// Every way in which a service could write the key back: as it is, inside of JSON and inside of an address.
void HideKeys(std::string& text, const WebKeys& keys) {
    for (const auto& [name, key] : keys.keys) {
        constexpr std::string_view kDigits = "0123456789ABCDEF";
        Wiped plain, json, web;
        plain.text.reserve(key->Size()), json.text.reserve(key->Size() * 2), web.text.reserve(key->Size() * 3);
        key->AppendTo(plain);
        for (const char letter : plain.text) {
            if (letter == '/' || letter == '"' || letter == '\\') json.text += '\\';
            json.text += letter;
            if (std::isalnum(static_cast<unsigned char>(letter)) || std::string_view("-_.~").contains(letter)) web.text += letter;
            else web.text += '%', web.text += kDigits[static_cast<unsigned char>(letter) >> 4], web.text += kDigits[static_cast<unsigned char>(letter) & 15];
        }
        for (const Wiped* each : {&plain, &json, &web}) Replace(text, each->text, kHidden);
    }
}

std::map<std::string, std::string> HeadersOf(void* web) {
    DWORD size = 0;
    WinHttpQueryHeaders(web, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    std::wstring wide(size / sizeof(wchar_t), L'\0');
    if (!size || !WinHttpQueryHeaders(web, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, wide.data(), &size, WINHTTP_NO_HEADER_INDEX)) return {};
    std::string text;
    std::ranges::transform(wide, std::back_inserter(text), [](wchar_t letter) { return letter < 0x80 ? static_cast<char>(letter) : '?'; });
    std::map<std::string, std::string> headers;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find("\r\n", at), text.size()), colon = text.find(':', at);
        if (colon < end) {
            std::string name = text.substr(at, colon - at);
            std::ranges::transform(name, name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            const size_t value = std::min(text.find_first_not_of(' ', colon + 1), end);
            headers[name] = text.substr(value, end - value);
        }
        at = end + 2;
    }
    return headers;
}

/// Waits for the start of the answer after the request left. Returns its status, 0 when there is none.
int ReadHead(void* web, WebReply& reply) {
    reply.mayHaveArrived = true;
    if (!WinHttpReceiveResponse(web, nullptr)) return reply.problem = Named(GetLastError()), 0;
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(web, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    reply.headers = HeadersOf(web);
    return static_cast<int>(status);
}

/// All of the answer after the request left.
WebReply ReadReply(void* web, size_t largest) {
    WebReply reply;
    const int status = ReadHead(web, reply);
    if (!reply.problem.empty()) return reply;
    std::vector<char> block(1 << 16);
    while (true) {
        DWORD read = 0;
        if (!WinHttpReadData(web, block.data(), static_cast<DWORD>(block.size()), &read)) return reply.problem = Named(GetLastError()), reply.body.clear(), reply; // half of an answer is none
        if (!read) break;
        reply.body.append(block.data(), read);
        if (reply.body.size() > largest) return reply.isTooLarge = true, reply.problem = "The answer is too large", reply.body.clear(), reply;
    }
    reply.status = status;
    return reply;
}

/// The same, given on as it comes.
WebReply ReadStream(void* web, const WebKeys& keys, const WebSink& sink) {
    WebReply reply;
    reply.status = ReadHead(web, reply);
    if (!reply.problem.empty()) return reply;
    for (auto& [name, value] : reply.headers) HideKeys(value, keys);
    std::string held;
    const auto give = [&](size_t size) {
        std::string piece = held.substr(0, size);
        held.erase(0, size);
        HideKeys(piece, keys);
        return piece.empty() || sink(reply, piece);
    };
    while (true) {
        DWORD size = 0, read = 0; // asked first, because Windows would wait until a whole block is full
        if (!WinHttpQueryDataAvailable(web, &size)) return reply.problem = Named(GetLastError()), reply;
        if (!size) break;
        const size_t before = held.size();
        held.resize(before + size);
        if (!WinHttpReadData(web, held.data() + before, size, &read)) return reply.problem = Named(GetLastError()), reply;
        held.resize(before + read);
        if (held.size() > kMostHeld) return reply.problem = "The answer is too large", reply;
        if (const size_t end = held.rfind('\n'); end != std::string::npos && !give(end + 1)) return reply;
    }
    give(held.size());
    return reply;
}

/// Sends the request, and `read` takes the answer.
template <typename Read>
WebReply Send(const WebRequest& request, const WebKeys& keys, Read read) {
    const std::optional<Parts> parts = PartsOf(request.address);
    if (!parts) return {.problem = "That address is not understood"};
    const bool hasKey = std::ranges::any_of(request.headers, [](const auto& header) { return !PlacesOf(header.second).empty(); });
    if (hasKey && !IsUnder(request.address, keys.addresses)) return {.problem = "The key of a service goes only to its own addresses"};

    const WebHandle session(WinHttpOpen(L"NextEditor/1.0", IsOwn(*parts) ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return {.problem = Named(GetLastError())};
    WinHttpSetTimeouts(session.get(), kConnect, kConnect, kSend, static_cast<int>(request.seconds * 1000));
    const WebHandle connection(WinHttpConnect(session.get(), parts->host.c_str(), parts->port, 0));
    const std::wstring method(request.method.begin(), request.method.end());
    const WebHandle web(connection ? WinHttpOpenRequest(connection.get(), method.c_str(), parts->path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, parts->isSafe ? WINHTTP_FLAG_SECURE : 0) : nullptr);
    if (!web) return {.problem = Named(GetLastError())};
    // Another address in an answer is not followed with a key, and nothing of the login of Windows goes out.
    DWORD follows = hasKey ? WINHTTP_OPTION_REDIRECT_POLICY_NEVER : WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP, without = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(web.get(), WINHTTP_OPTION_REDIRECT_POLICY, &follows, sizeof follows) || !WinHttpSetOption(web.get(), WINHTTP_OPTION_DISABLE_FEATURE, &without, sizeof without)) return {.problem = Named(GetLastError())};
    // Windows gives up on the headers of an answer after 90 seconds, which is less than a picture takes.
    if (DWORD patience = static_cast<DWORD>(request.seconds * 1000); !WinHttpSetOption(web.get(), WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &patience, sizeof patience)) return {.problem = Named(GetLastError())};
    if (!AddHeaders(web.get(), request, keys)) return {.problem = "A header of the request is not understood"};
    const DWORD size = static_cast<DWORD>(request.body.size());
    if (!WinHttpSendRequest(web.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, size ? const_cast<char*>(request.body.data()) : WINHTTP_NO_REQUEST_DATA, size, size, 0)) {
        const DWORD problem = GetLastError();
        return {.mayHaveArrived = !IsBeforeSending(problem), .problem = Named(problem)};
    }
    return read(web.get());
}

} // namespace

bool IsOwnComputer(const std::string& address) {
    const std::optional<Parts> parts = PartsOf(address);
    return parts && IsOwn(*parts);
}

bool IsUnder(const std::string& address, const std::vector<std::string>& allowed) {
    const std::optional<Parts> parts = PartsOf(address);
    if (!parts || (!parts->isSafe && !IsOwn(*parts))) return false;
    return std::ranges::any_of(allowed, [&](const std::string& each) {
        const std::optional<Parts> own = PartsOf(each);
        return own && own->host == parts->host && own->port == parts->port && own->isSafe == parts->isSafe && own->path.ends_with(L'/') && parts->path.starts_with(own->path);
    });
}

WebReply SendWeb(const WebRequest& request, const WebKeys& keys, size_t largest) {
    WebReply reply = Send(request, keys, [&](void* web) { return ReadReply(web, largest); });
    HideKeys(reply.body, keys), HideKeys(reply.problem, keys);
    for (auto& [name, value] : reply.headers) HideKeys(value, keys);
    return reply;
}

WebReply StreamWeb(const WebRequest& request, const WebKeys& keys, const WebSink& sink) {
    WebReply reply = Send(request, keys, [&](void* web) { return ReadStream(web, keys, sink); });
    HideKeys(reply.problem, keys);
    return reply;
}

} // namespace next
