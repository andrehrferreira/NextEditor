#pragma once
#include <string>
#include <string_view>

/// What an answer of OpenRouter, or of the router of the person, says about itself, in the form of the messages of Anthropic, whole or as a stream.
namespace next::models {

/// "minimax/minimax-m3[1m]" without the mark that only Claude Code reads.
std::string PlainModel(std::string name);

/// Reads the cost and the error of an answer while it goes by. Nothing else of it is kept.
class AnswerReader {
public:
    struct Read {
        /// The one of HTTP, or the one that an error in the middle of a stream stands for.
        int status = 0;
        /// In dollars, 0 when the service did not say.
        double cost = 0;
        std::string type, message;
    };

    /// The next piece, which ends at the end of a line, unless it is the last one.
    void Take(std::string_view piece);
    Read End(int status);

private:
    void TakeJson(std::string_view text);

    /// Of an answer that is no stream.
    std::string m_whole;
    bool m_isStream = false;
    Read m_read;
};

/// Why there is no answer of `service`, "openrouter" or "router", for the person. `type` is the name of the error, and "no-key" when none was asked. Status 0 is a connection
/// that did not work, and `message` says how.
std::string WordsOf(std::string_view service, int status, std::string_view type, const std::string& message, const std::string& model);

} // namespace next::models
