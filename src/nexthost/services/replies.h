#pragma once
#include "nexthost/services/service.h"
#include "platform/json_text.h"
#include <cstdint>
#include <string>
#include <string_view>

/// What the adapters share: the parts of a request and of an answer that many services write in the same way.
namespace next::services {

/// Making something takes minutes, and a service that makes it at once says nothing until it is there.
inline constexpr double kPatience = 600;

/// The key goes in `Authorization`, as most of them want it.
WebRequest PostJson(const std::string& address, const Json& body, double seconds = 60);
WebRequest GetJson(const std::string& address);
/// "data:image/png;base64,...".
std::string DataAddress(const Work::Picture& picture);

/// A text of an answer, empty when it is not there or something else.
std::string TextAt(const Json& object, const char* name);
/// An object of an answer, empty when it is not there or something else.
Json ObjectAt(const Json& object, const char* name);
double NumberAt(const Json& object, const char* name);
std::string Lower(std::string text);
/// The first letters of a text, at most so many bytes and none of them cut in the middle.
std::string CutText(const std::string& text, size_t most);
/// If this can be a part of an address, such as the name of a job at a service.
bool IsPlainName(std::string_view name);

/// Seconds of `retry-after`, 0 when it is not there. A date counts as not there.
int64_t RestOf(const WebReply& reply);
/// An answer that says to wait, or that the credit ended, with the time when it says one.
Outcome Resting(Answer answer, const WebReply& reply, std::string reason, int64_t now);
/// Nothing answered.
Outcome Unanswered(const WebReply& reply);
/// An answer that nobody knows. The reason says at least its status.
Outcome Unknown(const WebReply& reply, std::string reason, bool mayBeMade);
/// The pictures of an answer that is written as the images of OpenAI.
Outcome ReadPictures(const Json& answer);
/// "1200 credits", "0.5 credits".
std::string CreditWords(double credits);

} // namespace next::services
