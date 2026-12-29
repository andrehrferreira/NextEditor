#pragma once
#include "platform/json_text.h"
#include "platform/places.h"
#include "platform/process.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace next {

/// The program that speaks to the other models, nexthost, is only of Windows for now.
inline constexpr bool kHasOtherModels = *kProgramEnding != 0;

/// The kind of an account whose conversations are answered by OpenRouter and not by Anthropic. Empty is an account of Claude.
inline constexpr const char* kOpenRouterAccount = "openrouter";

struct OtherModel {
    const char* id;
    const char* name;
};
/// The ones that are offered. Any other name can be typed.
const std::vector<OtherModel>& OtherModels();
/// "MiniMax M3", or the name as it is when it is none of them.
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
    /// It is starting, and will be ready in a moment.
    bool IsStarting() const { return m_isWanted && !m_port && m_problem.empty(); }
    bool HasKey() const { return m_hasKey; }
    const std::string& Problem() const { return m_problem; }

    /// Keeps a key that this window sealed, or forgets it when `sealed` is empty. `reply` runs in an Update.
    void SetKey(const std::string& sealed, std::function<void(const std::string& problem)> reply);

    /// The variables with which Claude Code speaks to `model` for this conversation. The token in them is new and good only at the address.
    std::vector<std::wstring> Join(const std::string& conversation, const std::string& model);
    /// The token of the conversation is good for nothing from now on.
    void Leave(const std::string& conversation);
    News TakeNews(const std::string& conversation);

private:
    struct Line {
        std::string token, model;
    };
    void Start();
    void Take(const Json& said);
    void Tell(const std::string& conversation, const Line& line);

    Places m_places;
    ChildProcess m_process;
    bool m_isWanted = false, m_hasKey = false;
    /// The port of now, and the one that the conversations know.
    int m_port = 0, m_lastPort = 0;
    int m_starts = 0;
    double m_nextStart = 0;
    std::string m_problem;
    std::map<std::string, Line> m_lines;
    std::map<std::string, News> m_news;
    std::vector<std::function<void(const std::string&)>> m_replies;
};

} // namespace next
