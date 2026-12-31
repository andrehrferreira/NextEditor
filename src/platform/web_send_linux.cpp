#include "platform/web_keys.h"
#include <algorithm>
#include <cctype>
#include <curl/curl.h>
#include <optional>

/// Only what the editor itself asks for. The answers that come little by little are of nexthost, which is not on Linux yet.
namespace next {
namespace {

constexpr long kConnect = 15000; // milliseconds
constexpr long kMostRedirects = 10;

struct CloseCurl {
    void operator()(CURL* handle) const { curl_easy_cleanup(handle); }
    void operator()(CURLU* address) const { curl_url_cleanup(address); }
    void operator()(char* text) const { curl_free(text); }
    /// The headers can have a key.
    void operator()(curl_slist* headers) const {
        for (const curl_slist* each = headers; each; each = each->next) WipeMemory(each->data, std::string_view(each->data).size());
        curl_slist_free_all(headers);
    }
};

struct Parts {
    std::string scheme, host, port, path;
};

/// An address taken apart, as the request will use it. Nothing for one with a name before the host, a way up or a letter that has no
/// place there, because two programs could read it in two ways.
std::optional<Parts> PartsOf(const std::string& address) {
    if (std::ranges::any_of(address, [](unsigned char letter) { return letter <= ' ' || letter >= 0x7F || letter == '\\' || letter == '@'; }) || address.contains("..") || address.contains("%2e") || address.contains("%2E")) return std::nullopt;
    const std::unique_ptr<CURLU, CloseCurl> url(curl_url());
    if (!url || curl_url_set(url.get(), CURLUPART_URL, address.c_str(), 0) != CURLUE_OK) return std::nullopt;
    const auto part = [&](CURLUPart which) {
        char* found = nullptr;
        if (curl_url_get(url.get(), which, &found, CURLU_DEFAULT_PORT) != CURLUE_OK) return std::string();
        const std::unique_ptr<char, CloseCurl> text(found);
        return std::string(found);
    };
    Parts parts{part(CURLUPART_SCHEME), part(CURLUPART_HOST), part(CURLUPART_PORT), part(CURLUPART_PATH)};
    if (parts.host.empty() || (parts.scheme != "http" && parts.scheme != "https")) return std::nullopt;
    std::ranges::transform(parts.host, parts.host.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return parts;
}

bool IsOwn(const Parts& parts) { return parts.host == "localhost" || parts.host == "127.0.0.1" || parts.host == "[::1]"; }

std::string Named(CURLcode problem) {
    switch (problem) {
    case CURLE_COULDNT_CONNECT: return "Nothing answers at that address";
    case CURLE_COULDNT_RESOLVE_HOST: return "The address was not found. Is the computer online?";
    case CURLE_OPERATION_TIMEDOUT: return "No answer in time";
    case CURLE_PEER_FAILED_VERIFICATION: return "The certificate of the service is not good";
    case CURLE_GOT_NOTHING:
    case CURLE_PARTIAL_FILE:
    case CURLE_SEND_ERROR:
    case CURLE_RECV_ERROR: return "The connection ended before the answer";
    default: return curl_easy_strerror(problem);
    }
}

/// These come before the request does.
bool IsBeforeSending(CURLcode problem) {
    return problem == CURLE_COULDNT_CONNECT || problem == CURLE_COULDNT_RESOLVE_HOST || problem == CURLE_COULDNT_RESOLVE_PROXY || problem == CURLE_PEER_FAILED_VERIFICATION || problem == CURLE_SSL_CONNECT_ERROR;
}

struct Arriving {
    WebReply reply = {};
    size_t largest = 0;
};

size_t TakeBody(char* block, size_t size, size_t count, void* to) {
    auto& arriving = *static_cast<Arriving*>(to);
    arriving.reply.body.append(block, size * count);
    if (arriving.reply.body.size() <= arriving.largest) return size * count;
    arriving.reply.isTooLarge = true;
    return 0; // ends the answer
}

size_t TakeHeader(char* block, size_t size, size_t count, void* to) {
    auto& headers = static_cast<Arriving*>(to)->reply.headers;
    std::string_view line(block, size * count);
    if (line.starts_with("HTTP/")) headers.clear(); // of the answer that named another address
    while (line.ends_with('\n') || line.ends_with('\r')) line.remove_suffix(1);
    if (const size_t colon = line.find(':'); colon != std::string_view::npos) {
        std::string name(line.substr(0, colon));
        std::ranges::transform(name, name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
        headers[name] = line.substr(std::min(line.find_first_not_of(' ', colon + 1), line.size()));
    }
    return size * count;
}

} // namespace

bool IsOwnComputer(const std::string& address) {
    const std::optional<Parts> parts = PartsOf(address);
    return parts && IsOwn(*parts);
}

bool IsUnder(const std::string& address, const std::vector<std::string>& allowed) {
    const std::optional<Parts> parts = PartsOf(address);
    if (!parts || (parts->scheme != "https" && !IsOwn(*parts))) return false;
    return std::ranges::any_of(allowed, [&](const std::string& each) {
        const std::optional<Parts> own = PartsOf(each);
        return own && own->host == parts->host && own->port == parts->port && own->scheme == parts->scheme && own->path.ends_with('/') && parts->path.starts_with(own->path);
    });
}

WebReply SendWeb(const WebRequest& request, const WebKeys& keys, size_t largest) {
    const std::optional<Parts> parts = PartsOf(request.address);
    if (!parts) return {.problem = "That address is not understood"};
    const bool hasKey = std::ranges::any_of(request.headers, [](const auto& header) { return HasPlaceOfKey(header.second); });
    if (hasKey && !IsUnder(request.address, keys.addresses)) return {.problem = "The key of a service goes only to its own addresses"};
    const std::unique_ptr<CURL, CloseCurl> web(curl_easy_init());
    if (!web) return {.problem = "libcurl could not be used"};
    std::unique_ptr<curl_slist, CloseCurl> headers(curl_slist_append(nullptr, "Expect:")); // a server that does not know it would hold the body up
    for (const auto& [name, value] : request.headers) {
        if ((name + value).find_first_of("\r\n") != std::string::npos) return {.problem = "A header of the request is not understood"};
        Wiped line;
        if (!WriteHeader(name, value, keys, line)) continue;
        curl_slist* const longer = curl_slist_append(headers.get(), line.text.c_str());
        if (!longer) return {.problem = "libcurl could not be used"};
        [[maybe_unused]] const curl_slist* const before = headers.release();
        headers.reset(longer);
    }

    Arriving arriving{.largest = largest};
    CURL* const handle = web.get();
    curl_easy_setopt(handle, CURLOPT_URL, request.address.c_str());
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https");
    if (IsOwn(*parts)) curl_easy_setopt(handle, CURLOPT_NOPROXY, "*");
    if (!request.body.empty()) {
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
    }
    curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
    // Another address in an answer is not followed with a key, and a secure one never leads to one that is not.
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, hasKey || request.staysThere ? 0L : 1L);
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, parts->scheme == "https" ? "https" : "http,https");
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, kMostRedirects);
    curl_easy_setopt(handle, CURLOPT_USERAGENT, "NextEditor/1.0");
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L); // signals would reach other threads
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, request.connects > 0 ? static_cast<long>(request.connects * 1000) : kConnect);
    // Not for all of it, only for a server that says nothing for this long.
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, std::max(1L, static_cast<long>(request.seconds)));
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, TakeBody);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &arriving);
    curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, TakeHeader);
    curl_easy_setopt(handle, CURLOPT_HEADERDATA, &arriving);
    const CURLcode result = curl_easy_perform(handle);

    WebReply& reply = arriving.reply;
    reply.mayHaveArrived = !IsBeforeSending(result);
    if (reply.isTooLarge) reply.problem = "The answer is too large";
    else if (result != CURLE_OK) reply.problem = Named(result);
    if (reply.problem.empty()) {
        long status = 0;
        curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
        reply.status = static_cast<int>(status);
    } else {
        reply.body.clear(); // half of an answer is none
    }
    HideKeys(reply.body, keys), HideKeys(reply.problem, keys);
    for (auto& [name, value] : reply.headers) HideKeys(value, keys);
    return std::move(reply);
}

} // namespace next
