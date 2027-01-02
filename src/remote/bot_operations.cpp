#include "agent/relay.h"
#include "app/app.h"
#include "remote/host_asks.h"
#include <stdexcept>

/// How a message of a bot arrives in a window. Only the host asks for it. See docs/specs/bots.md.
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

} // namespace

std::vector<RemoteOperation> BotOperations() {
    return {
        {"take_bot", "What a bot of the person sends to a conversation, or to a new one.", R"({"session": {"type": "string"}, "isNew": {"type": "boolean"}, "bot": {"type": "string"}, "text": {"type": "string"}})", {"bot", "text"}, RemoteEffect::Changes, TakeBot, true},
    };
}

} // namespace next
