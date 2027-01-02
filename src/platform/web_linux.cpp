#if !defined(_WIN32)

#include "platform/web.h"
#include "platform/web_send.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <curl/curl.h>
#include <mutex>

namespace next {
namespace {

void EnsureCurlInit() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::string LowerCopy(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string Trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

bool ExpandHeaderKeys(const std::string& raw, const WebKeys& keys, std::string& out, bool& usedKey, std::vector<std::string>& usedSecrets) {
    out.clear();
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t open = raw.find('{', pos);
        if (open == std::string::npos) {
            out.append(raw, pos, std::string::npos);
            return true;
        }
        const size_t close = raw.find('}', open + 1);
        if (close == std::string::npos) {
            out.append(raw, pos, std::string::npos);
            return true;
        }
        out.append(raw, pos, open - pos);
        const std::string name = raw.substr(open + 1, close - open - 1);
        const auto found = keys.keys.find(name);
        if (found == keys.keys.end() || !found->second) return false;
        Wiped secret;
        found->second->AppendTo(secret);
        out += secret.text;
        usedKey = true;
        if (!secret.text.empty()) usedSecrets.push_back(secret.text);
        pos = close + 1;
    }
    return true;
}

void ScrubSecrets(std::string& text, const std::vector<std::string>& secrets) {
    for (const std::string& secret : secrets) {
        if (secret.empty()) continue;
        size_t at = 0;
        while ((at = text.find(secret, at)) != std::string::npos) {
            text.replace(at, secret.size(), "[key]");
            at += 5;
        }
    }
}

struct ReadWebCtx {
    std::string body;
    size_t largest = 0;
    bool tooLarge = false;
};

size_t ReadWebWrite(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<ReadWebCtx*>(userdata);
    const size_t total = size * nmemb;
    if (ctx->largest > 0 && ctx->body.size() + total > ctx->largest) {
        ctx->tooLarge = true;
        ctx->body.clear();
        return 0;
    }
    ctx->body.append(ptr, total);
    return total;
}

struct SendWebCtx {
    WebReply reply;
    size_t largest = 0;
    WebSink sink;
    std::string pending;
    std::vector<std::string> secrets;
};

size_t HeaderCallback(char* buffer, size_t size, size_t nitems, void* userdata) {
    auto* ctx = static_cast<SendWebCtx*>(userdata);
    const size_t total = size * nitems;
    const std::string line(buffer, total);
    if (line.starts_with("HTTP/")) {
        ctx->reply.headers.clear();
        return total;
    }
    const size_t colon = line.find(':');
    if (colon != std::string::npos) {
        std::string key = LowerCopy(Trim(line.substr(0, colon)));
        std::string val = Trim(line.substr(colon + 1));
        ScrubSecrets(val, ctx->secrets);
        if (!key.empty()) ctx->reply.headers[std::move(key)] = std::move(val);
    }
    return total;
}

size_t SendBodyCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<SendWebCtx*>(userdata);
    const size_t total = size * nmemb;
    if (ctx->sink) {
        long status = 0;
        ctx->pending.append(ptr, total);
        const size_t nl = ctx->pending.rfind('\n');
        if (nl != std::string::npos) {
            std::string piece = ctx->pending.substr(0, nl + 1);
            ctx->pending.erase(0, nl + 1);
            ScrubSecrets(piece, ctx->secrets);
            (void)status;
            if (!ctx->sink(ctx->reply, piece)) return 0;
        }
        return total;
    }
    if (ctx->largest > 0 && ctx->reply.body.size() + total > ctx->largest) {
        ctx->reply.isTooLarge = true;
        ctx->reply.body.clear();
        return 0;
    }
    ctx->reply.body.append(ptr, total);
    return total;
}

WebReply ExecuteWeb(const WebRequest& request, const WebKeys& keys, size_t largest, const WebSink& sink) {
    EnsureCurlInit();
    SendWebCtx ctx;
    ctx.largest = largest;
    ctx.sink = sink;

    bool usedKey = false;
    std::vector<std::string> expandedHeaders;
    for (const auto& [name, rawVal] : request.headers) {
        std::string expanded;
        if (!ExpandHeaderKeys(rawVal, keys, expanded, usedKey, ctx.secrets)) continue;
        expandedHeaders.push_back(name + ": " + expanded);
    }

    if (usedKey && !IsUnder(request.address, keys.addresses)) {
        ctx.reply.problem = "Refusing to send a key to an address outside its allowlist";
        return ctx.reply;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        ctx.reply.problem = "curl_easy_init failed";
        return ctx.reply;
    }

    struct curl_slist* headerList = nullptr;
    for (const auto& h : expandedHeaders) headerList = curl_slist_append(headerList, h.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, request.address.c_str());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    if (headerList) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);
    if (!request.body.empty()) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
    }
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, (request.staysThere || usedKey) ? 0L : 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(std::max(1.0, request.seconds) * 1000.0));
    if (request.connects > 0) curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(request.connects * 1000.0));
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HeaderCallback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, SendBodyCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NextEditor/0.9");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    ctx.reply.status = static_cast<int>(httpCode);
    if (rc != CURLE_OK && !ctx.reply.isTooLarge && !ctx.sink) {
        ctx.reply.problem = curl_easy_strerror(rc);
        ScrubSecrets(ctx.reply.problem, ctx.secrets);
    } else if (rc != CURLE_OK && rc != CURLE_WRITE_ERROR) {
        ctx.reply.problem = curl_easy_strerror(rc);
        ScrubSecrets(ctx.reply.problem, ctx.secrets);
    }
    if (ctx.sink && !ctx.pending.empty()) {
        ScrubSecrets(ctx.pending, ctx.secrets);
        ctx.sink(ctx.reply, ctx.pending);
        ctx.pending.clear();
    }
    if (!ctx.reply.body.empty()) ScrubSecrets(ctx.reply.body, ctx.secrets);

    if (headerList) curl_slist_free_all(headerList);
    curl_easy_cleanup(curl);
    return ctx.reply;
}

} // namespace

WebAnswer ReadWeb(const std::string& address, size_t largest) {
    EnsureCurlInit();
    WebAnswer answer;
    CURL* curl = curl_easy_init();
    if (!curl) return answer;

    ReadWebCtx ctx;
    ctx.largest = largest;
    curl_easy_setopt(curl, CURLOPT_URL, address.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, ReadWebWrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NextEditor/0.9");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    answer.status = static_cast<int>(httpCode);
    answer.isTooLarge = ctx.tooLarge;
    if (rc == CURLE_OK && !ctx.tooLarge) answer.body = std::move(ctx.body);
    curl_easy_cleanup(curl);
    return answer;
}

bool IsOwnComputer(const std::string& address) {
    return address.starts_with("http://127.0.0.1") || address.starts_with("http://localhost") ||
           address.starts_with("http://[::1]") || address.starts_with("https://127.0.0.1") ||
           address.starts_with("https://localhost") || address.starts_with("https://[::1]");
}

bool IsUnder(const std::string& address, const std::vector<std::string>& allowed) {
    for (const auto& base : allowed) {
        if (address == base || (address.starts_with(base) && (base.ends_with('/') || address[base.size()] == '/' || address[base.size()] == '?'))) {
            return true;
        }
    }
    return false;
}

WebReply SendWeb(const WebRequest& request, const WebKeys& keys, size_t largest) {
    return ExecuteWeb(request, keys, largest, {});
}

WebReply StreamWeb(const WebRequest& request, const WebKeys& keys, const WebSink& sink) {
    return ExecuteWeb(request, keys, 0, sink);
}

} // namespace next

#endif
