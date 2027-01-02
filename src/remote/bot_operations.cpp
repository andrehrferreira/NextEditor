#include "agent/relay.h"
#include "app/app.h"
#include "platform/files.h"
#include "remote/host_asks.h"
#include <algorithm>
#include <charconv>
#include <stdexcept>

/// How a message of a bot arrives in a window, and how an agent proposes a bot. See docs/specs/bots.md.
namespace next {
namespace {

std::optional<Json> TakeBot(App& app, RemoteCall& call) {
    CheckHost(app, call);
    const std::string bot = call.Get<std::string>("bot", ""), text = call.Get<std::string>("text", "");
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error("The bot has no words");
    const bool isNew = call.Get<bool>("isNew", false);
    const Conversation& now = isNew ? app.chat.Active() : Asked(app, call);
    if (app.chat.MustAskTrust(now)) {
        app.chat.AskTrust("The bot \"" + bot + "\" wants to write to an agent here.");
        throw std::runtime_error("That window asks first if you trust its folder");
    }
    if (!isNew && now.IsWorking()) throw std::runtime_error("That conversation is at work again");
    Conversation& tab = isNew ? app.chat.AddQuiet() : Asked(app, call);
    Json taken;
    try {
        taken = app.chat.TakeBot(app, tab, bot, text);
        if (isNew) tab.Rename(bot), taken["conversation"] = bot;
    } catch (...) {
        if (isNew) app.chat.Close(tab);
        throw;
    }
    app.Log(LogLevel::Info, "Host", "A bot wrote to a conversation");
    return taken;
}

/// Minutes since midnight of "08:30".
int MinuteOf(const std::string& time) {
    int hour = -1, minute = -1;
    const char* const end = time.data() + time.size();
    const auto [colon, problem] = std::from_chars(time.data(), end, hour);
    if (problem == std::errc() && colon != end && *colon == ':' && std::from_chars(colon + 1, end, minute).ptr == end && hour >= 0 && hour < 24 && minute >= 0 && minute < 60) return hour * 60 + minute;
    throw std::runtime_error("The time has to be like 08:30");
}

/// An agent writes the bot, and only the person saves it or turns it on.
std::optional<Json> ProposeBot(App& app, RemoteCall& call) {
    constexpr size_t kLongestName = 40, kLongestText = 4000; // as the host takes them
    const std::string name = call.Get<std::string>("name", ""), text = call.Get<std::string>("text", ""), when = call.Get<std::string>("when", "");
    if (name.empty() || name.size() > kLongestName || text.find_first_not_of(" \t\r\n") == std::string::npos || text.size() > kLongestText) throw std::runtime_error("A bot needs a name of at most 40 letters and words of at most 4000");
    if (when != "ended" && when != "failed" && when != "time") throw std::runtime_error("'when' is ended, failed or time");
    const bool isTime = when == "time", isEverywhere = !isTime && call.Get<bool>("everyProject", false);
    const Json bot = {{"id", ""}, {"name", name}, {"text", text}, {"when", when}, {"isOn", true}, {"folder", isEverywhere ? "" : PathText(app.folder)}, {"isNew", call.Get<bool>("isNew", false)}, {"longerThan", std::clamp(call.Get<int>("minutes", 2), 0, 30) * 60}, {"minute", isTime ? MinuteOf(call.Get<std::string>("time", "")) : 0}, {"isWorkday", call.Get<bool>("isWorkday", false)}};
    if (!app.bots.Propose(bot)) throw std::runtime_error("The person has a bot open in that window now. Try again later");
    return Json{{"isSaved", false}, {"next", "The person reads it in the window that is open now and presses Save. Only the person can, so do not say that it works already"}};
}

} // namespace

std::vector<RemoteOperation> BotOperations() {
    return {
        {"propose_bot", "Writes a bot for the person, which sends these words to an agent by itself when an agent finishes a turn ('ended', of at least 'minutes'), when one fails ('failed') or at a time of day ('time', as 08:30). Opens the window where the person reads, changes and saves it: only the person can. Each time it works costs tokens. Use it when the person asks for something to happen by itself.", R"({"name": {"type": "string"}, "text": {"type": "string", "description": "What it says to the agent"}, "when": {"type": "string", "enum": ["ended", "failed", "time"]}, "minutes": {"type": "integer"}, "time": {"type": "string"}, "isWorkday": {"type": "boolean", "description": "Only Monday to Friday"}, "isNew": {"type": "boolean", "description": "In a new conversation, which knows nothing of this one"}, "everyProject": {"type": "boolean"}})", {"name", "text", "when"}, RemoteEffect::Changes, ProposeBot},
        {"take_bot", "What a bot of the person sends to a conversation, or to a new one.", R"({"session": {"type": "string"}, "isNew": {"type": "boolean"}, "bot": {"type": "string"}, "text": {"type": "string"}})", {"bot", "text"}, RemoteEffect::Changes, TakeBot, true},
    };
}

} // namespace next
