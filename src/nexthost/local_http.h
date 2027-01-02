#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#ifdef _WIN32
#include <winsock2.h>
#else
using SOCKET = int;
using ULONGLONG = unsigned long long;
inline constexpr SOCKET INVALID_SOCKET = -1;
#endif

/// The little of HTTP that an address on this computer needs: the one of the models (models/address.h) and the one of the programs of
/// the developer (services/programs.h). Only 127.0.0.1, one request for each connection.
namespace next::http {

struct Request {
    std::string method, path;
    /// The names in small letters.
    std::map<std::string, std::string> headers;
    /// After ReadHead only what came with the head.
    std::string body;
    std::string Header(const char* name) const;
};

/// Listens on 127.0.0.1 alone, on `port` or on any for 0, and says which one it is. INVALID_SOCKET when that port is taken.
SOCKET Listen(unsigned short& port);
/// The start of a request, up to its body. Nothing when it is not one, or takes too long.
std::optional<Request> ReadHead(SOCKET socket);
/// The rest of it, of at most `most` bytes. False when it does not say how long it is, is too long, or is not there after `longest`
/// milliseconds, 0 for as long as something comes.
bool ReadBody(SOCKET socket, Request& request, size_t most, ULONGLONG longest = 0);
/// A page of a browser says where it comes from, or the other name that it gives to this address.
bool IsFromHere(const Request& request, unsigned short port);
/// The token of `Authorization: Bearer`, empty without one.
std::string BearerOf(const Request& request);
bool SendAll(SOCKET socket, const std::string& bytes);
/// An answer in JSON. `more` are lines of its head.
void Answer(SOCKET socket, int status, const std::string& body, const char* more = "");
/// If who asked closed the connection while it waits.
bool HasLeft(SOCKET socket);
/// Reads and forgets what still comes, or Windows would throw away an answer that was given before the end of the request.
void End(SOCKET socket);

} // namespace next::http
