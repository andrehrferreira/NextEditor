#pragma once
#include "platform/json_text.h"
#include "platform/places.h"
#include "platform/process.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// The program that speaks to the other models, nexthost, is only of Windows for now.
inline constexpr bool kHasOtherModels = *kProgramEnding != 0;

/// The kind of an account whose conversations are answered by OpenRouter and not by Anthropic. Empty is an account of Claude.
inline constexpr const char* kOpenRouterAccount = "openrouter";
/// The same for the router of the person, 9router on this computer, which has their plans of Grok and Kimi.
inline constexpr const char* kRouterAccount = "router";
/// The name of the account of a service.
std::string NameOfOtherService(const std::string& service);

struct OtherModel {
    const char* id;
    const char* name;
};
/// The ones that are offered. Any other name can be typed.
const std::vector<OtherModel>& OtherModels();
/// One that the router has now.
struct RouterModel {
    std::string id;
    bool isOffered = false;
};
/// If a name is one of the router: only Grok and Kimi, because it can have accounts of Claude too.
bool IsRouterModel(const std::string& id);
/// "MiniMax M3", "Grok 4.7" for "xai/grok-4.7", or the name as it is when it is none of them.
std::string NameOfOtherModel(const std::string& id);
/// "$0.0031" or "$1.20", empty for nothing.
std::string CostText(double dollars);

/// The conversations with a model of another company. Claude Code speaks to an address on this computer, which nexthost.exe serves in a
/// process of its own, and that one puts the key in. So neither the editor nor an agent has the key. See docs/specs/ai-services.md.
class ModelService {
public:
    struct Places {
        /// Folder of what the editor remembers. Empty for a check that remembers nothing, which has no service.
        std::filesystem::path store;
        /// More arguments for nexthost.exe, from a check.
        std::vector<std::string> options;
        bool isHidden = false;
    };
    /// What the address told about the last answers of a conversation, since it was asked for the last time.
    struct News {
        double cost = 0;
        /// Why the last one did not work, for the person.
        std::string problem;
    };

    void Open(Places places);
    /// Somebody needs it, so it runs from now on until the window closes. Call it as often as wanted.
    void Want();
    /// Reads what the address said, and brings it back when it fell. Call once per frame.
    void Update();
    bool IsReady() const { return m_port != 0; }
    /// It is starting, and will be ready in a moment. For the router also until it is known if there is one.
    bool IsStarting(std::string_view service = kOpenRouterAccount) const { return m_isWanted && m_problem.empty() && (!m_port || (service == kRouterAccount && m_router == Router::Unknown)); }
    bool HasKey(std::string_view service = kOpenRouterAccount) const { return service == kRouterAccount ? m_hasRouterKey : m_hasKey; }
    const std::string& Problem() const { return m_problem; }

    /// Asks again if the router is there, for a menu or a page that shows it. Call it as often as wanted: it is asked at most once a minute.
    void LookAtRouter();
    bool IsRouterThere() const { return m_router == Router::There; }
    /// What the router has, nothing while it does not answer.
    const std::vector<RouterModel>& RouterModels() const { return m_routerModels; }
    /// For a check: "off" when nobody may ask it, "starting", "gone", "no key" or "there".
    const char* RouterText() const;
    /// The room of a model in tokens, as the router said it last. 0 when nobody said it.
    int64_t SizeOf(const std::string& model) const;
    /// The name with which Claude Code gives the model the right room.
    std::string SpelledName(const std::string& model) const;

    /// Keeps a key that this window sealed, or forgets it when `sealed` is empty. `reply` runs in an Update.
    void SetKey(const std::string& service, const std::string& sealed, std::function<void(const std::string& problem)> reply);

    /// The variables with which Claude Code speaks to `model` for this conversation. The token in them is new and good only at the address.
    std::vector<std::wstring> Join(const std::string& conversation, const std::string& service, const std::string& model);
    /// The token of the conversation is good for nothing from now on.
    void Leave(const std::string& conversation);
    News TakeNews(const std::string& conversation);

private:
    struct Line {
        std::string token, service, model;
    };
    /// Off is a check without a stand-in, which never asks the one of the person.
    enum class Router { Unknown, Off, Gone, There };
    void Start();
    void Take(const Json& said);
    void Tell(const std::string& conversation, const Line& line);

    Places m_places;
    ChildProcess m_process;
    bool m_isWanted = false, m_hasKey = false, m_hasRouterKey = false;
    Router m_router = Router::Unknown;
    std::vector<RouterModel> m_routerModels;
    /// Also of a model that the router does not have now, because a conversation may still use it.
    std::map<std::string, int64_t> m_sizes;
    double m_nextLook = 0;
    /// The port of now, and the one that the conversations know.
    int m_port = 0, m_lastPort = 0;
    int m_starts = 0;
    double m_nextStart = 0;
    std::string m_problem;
    std::map<std::string, Line> m_lines;
    std::map<std::string, News> m_news;
    struct Reply {
        std::string service;
        std::function<void(const std::string&)> tell;
    };
    std::vector<Reply> m_replies;
};

} // namespace next
