#include "platform/web.h"
#include <curl/curl.h>
#include <memory>
#include <mutex>

namespace next {
namespace {

constexpr long kTimeout = 10000; // milliseconds
constexpr long kMostRedirects = 10;

struct Arriving {
    std::string body;
    size_t largest = 0;
    bool isTooLarge = false;
};

size_t Take(char* block, size_t size, size_t count, void* to) {
    auto& arriving = *static_cast<Arriving*>(to);
    arriving.body.append(block, size * count);
    if (arriving.body.size() <= arriving.largest) return size * count;
    arriving.isTooLarge = true;
    return 0; // ends the download
}

struct CloseHandleOfWeb {
    void operator()(CURL* handle) const { curl_easy_cleanup(handle); }
};

} // namespace

WebAnswer ReadWeb(const std::string& address, size_t largest) {
    static std::once_flag started;
    std::call_once(started, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    const std::unique_ptr<CURL, CloseHandleOfWeb> request(curl_easy_init());
    if (!request) return {};
    Arriving arriving{{}, largest, false};
    CURL* const handle = request.get();
    curl_easy_setopt(handle, CURLOPT_URL, address.c_str());
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https");
    // As Windows does it, a secure address never leads to one that is not.
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, address.starts_with("https:") ? "https" : "http,https");
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, kMostRedirects);
    curl_easy_setopt(handle, CURLOPT_USERAGENT, "plugin-list/1.0");
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L); // signals would reach other threads
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, kTimeout);
    // No limit for all of it, only for a server that says nothing for this long.
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, kTimeout / 1000);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, Take);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &arriving);
    const CURLcode result = curl_easy_perform(handle);
    long status = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    if (arriving.isTooLarge) return {static_cast<int>(status), {}, true};
    // One that broke in the middle of the body gives what came, as on Windows. One that never got an answer gives nothing.
    const bool isCut = (result == CURLE_PARTIAL_FILE || result == CURLE_RECV_ERROR || result == CURLE_OPERATION_TIMEDOUT) && status >= 200 && (status < 300 || status >= 400);
    if (result != CURLE_OK && !isCut) return {};
    return {static_cast<int>(status), std::move(arriving.body), false};
}

} // namespace next
