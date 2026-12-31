#pragma once
#include "platform/secret_text.h"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

/// Requests to a service that wants a key. The key is put in here and nowhere else, so whoever writes a request never has it.
namespace next {

struct WebRequest {
    std::string method = "GET";
    std::string address = {};
    /// `{key}` in a value is the place of the key with that name. Nothing else in a request is looked at for it.
    std::vector<std::pair<std::string, std::string>> headers = {};
    std::string body = {};
    /// How long the service may say nothing.
    double seconds = 60;
    /// How long the connection may take, 0 for the usual time.
    double connects = 0;
    /// Another address that the answer names is not followed, but comes back in the header "location".
    bool staysThere = false;
};

struct WebReply {
    /// HTTP status, 0 when nothing answered.
    int status = 0;
    /// The headers, with their names in small letters.
    std::map<std::string, std::string> headers = {};
    std::string body = {};
    bool isTooLarge = false;
    /// The service may have the request. Without it nothing was made there.
    bool mayHaveArrived = false;
    /// Why there is no answer.
    std::string problem = {};
};

/// The keys of one service, by the name between the braces, and the only addresses that they go to.
struct WebKeys {
    std::map<std::string, std::shared_ptr<const SecretText>> keys = {};
    std::vector<std::string> addresses = {};
};

/// If an address is one of these or under it: the same scheme, host and port, and a path that begins with theirs. Without https only
/// this computer counts.
bool IsUnder(const std::string& address, const std::vector<std::string>& allowed);
/// This computer, by one of its own names.
bool IsOwnComputer(const std::string& address);

/// Sends a request and waits for the answer, so never on the thread of the window or of the host. A request with the place of a key
/// goes only to the addresses of `keys`, and follows no other address that the answer names. A header whose key is not there is left
/// out. A key that comes back in the answer is changed to [key].
WebReply SendWeb(const WebRequest& request, const WebKeys& keys, size_t largest);

/// Takes the next piece of an answer, with its status and its headers. Returns false when nobody wants the rest.
using WebSink = std::function<bool(const WebReply& head, std::string_view piece)>;
/// SendWeb for an answer that comes little by little: each piece goes to `sink` as soon as its last line is whole, because a key could
/// come back in two halves. The body of what it returns is empty, and `problem` says why the answer ended before its end.
WebReply StreamWeb(const WebRequest& request, const WebKeys& keys, const WebSink& sink);

} // namespace next
