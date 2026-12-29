#include "agent/model_service.h"
#include "agent/claude_link.h"
#include "nexthost/places.h"
#include "platform/files.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <utility>
#include <windows.h>

#include <bcrypt.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kTriesAgain = 2; // seconds
/// It fell so often that something is wrong with it.
constexpr int kMostStarts = 6;
/// Claude Code takes 200 thousand tokens for the room of a model that it does not know. With this mark it takes a million.
constexpr const char* kMillion = "[1m]";

double Clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string NewToken() {
    std::array<unsigned char, 32> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
    std::string token = "nexteditor-";
    for (const unsigned char each : random) token += std::format("{:02x}", each);
    return token;
}

std::string Plain(std::string model) {
    if (model.ends_with(kMillion)) model.resize(model.size() - std::string_view(kMillion).size());
    return model;
}

} // namespace

const std::vector<OtherModel>& OtherModels() {
    // Each one takes tools and a million tokens, by the list of openrouter.ai/api/v1/models of 2026-12-28.
    static const std::vector<OtherModel> models = {{"minimax/minimax-m3[1m]", "MiniMax M3"},           {"minimax/minimax-m4[1m]", "MiniMax M4"},           {"minimax/minimax-m3.1-flash[1m]", "MiniMax M3.1 Flash"},
                                                   {"z-ai/glm-5.4[1m]", "GLM 5.4"},                    {"moonshotai/kimi-k3.1-pro[1m]", "Kimi K3.1 Pro"}, {"deepseek/deepseek-v4.1-flash[1m]", "DeepSeek V4.1 Flash"}};
    return models;
}

std::string NameOfOtherModel(const std::string& id) {
    const auto known = std::ranges::find_if(OtherModels(), [&](const OtherModel& model) { return Plain(model.id) == Plain(id); });
    return known == OtherModels().end() ? Plain(id) : known->name;
}

std::string CostText(double dollars) { return dollars <= 0 ? "" : dollars < 0.1 ? std::format("${:.4f}", dollars) : std::format("${:.2f}", dollars); }

void ModelService::Open(Places places) { m_places = std::move(places); }

void ModelService::Want() {
    if (std::exchange(m_isWanted, true)) return;
    if (m_places.store.empty()) return void(m_problem = "This window has no store, so it has no place for a key");
    Start();
}

void ModelService::Start() {
    // A copy, as the host has, so that a new build of the editor finds its file free.
    const fs::path program = OwnProgram().parent_path() / nexthost::kProgram, folder = m_places.store / nexthost::kFolder / "models";
    const fs::path copy = folder / (nexthost::BuildOf(program) + ".exe");
    std::error_code problem;
    if (!fs::exists(copy, problem)) {
        fs::create_directories(folder, problem);
        for (const fs::directory_entry& old : fs::directory_iterator(folder, problem))
            if (std::error_code isUsed; old.path() != copy) fs::remove(old.path(), isUsed); // another window may still run it
        const fs::path unfinished = folder / std::format("{}.new", OwnId());
        fs::copy_file(program, unfinished, fs::copy_options::overwrite_existing, problem);
        fs::rename(unfinished, copy, problem);
    }
    std::vector<std::string> arguments = {"--store", PathText(m_places.store), "--models", std::to_string(m_lastPort)};
    if (m_places.isHidden) arguments.emplace_back("--hidden");
    arguments.insert(arguments.end(), m_places.options.begin(), m_places.options.end());
    m_port = 0, m_nextStart = Clock() + kTriesAgain;
    if (++m_starts > kMostStarts || !m_process.Start(copy, arguments, folder)) m_problem = "The program that speaks to OpenRouter does not start: " + PathText(copy);
}

void ModelService::Update() {
    if (!m_isWanted || m_places.store.empty()) return;
    const bool isAlive = m_process.IsRunning(); // asked before reading, so that the last lines are not lost
    for (const std::string& line : m_process.ReadLines()) Take(Json::parse(line, nullptr, false));
    if (isAlive || !m_problem.empty()) return;
    m_port = 0;
    for (const auto& reply : std::exchange(m_replies, {})) reply("The program that speaks to OpenRouter ended. Try again");
    if (Clock() >= m_nextStart) Start();
}

void ModelService::Take(const Json& said) {
    const std::string what = TextOf(said, "is");
    if (what == "ready" || what == "key") m_hasKey = FlagOf(said, "hasKey");
    if (what == "ready") {
        m_port = m_lastPort = static_cast<int>(NumberOf(said, "port"));
        for (const auto& [conversation, line] : m_lines) Tell(conversation, line);
    }
    // One that tells nothing wrong may also come because the file changed. Then the answer to the order has the same words.
    if (what == "key" && !m_replies.empty()) {
        const auto reply = std::move(m_replies.front());
        m_replies.erase(m_replies.begin());
        reply(TextOf(said, "problem"));
    }
    if (what != "answer") return;
    News& news = m_news[TextOf(said, "id")];
    news.cost += NumberOf(said, "cost");
    news.problem = TextOf(said, "problem");
}

void ModelService::SetKey(const std::string& sealed, std::function<void(const std::string& problem)> reply) {
    Want();
    if (!m_process.IsRunning()) return reply(m_problem.empty() ? "The program that keeps the key does not run yet. Try again" : m_problem);
    m_replies.push_back(std::move(reply));
    Json order = {{"do", "key"}};
    if (!sealed.empty()) order["sealed"] = sealed;
    m_process.SendLine(OneLine(order));
}

void ModelService::Tell(const std::string& conversation, const Line& line) { m_process.SendLine(OneLine({{"do", "open"}, {"id", conversation}, {"token", line.token}, {"model", Plain(line.model)}})); }

std::vector<std::wstring> ModelService::Join(const std::string& conversation, const std::string& model) {
    const Line& line = m_lines[conversation] = {NewToken(), model};
    if (line.token.empty() || !m_port) return {};
    m_news.erase(conversation);
    Tell(conversation, line);
    const std::wstring name = PathFrom(model).wstring(), token(line.token.begin(), line.token.end());
    std::vector<std::wstring> variables = {std::format(L"ANTHROPIC_BASE_URL=http://127.0.0.1:{}", m_port), L"ANTHROPIC_AUTH_TOKEN=" + token, L"ANTHROPIC_API_KEY=",
                                           L"CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC=1"}; // the rest goes to Anthropic, which has nothing to do with this
    // Also the small requests and the agents, or Claude Code would ask for a model of Anthropic there.
    for (const wchar_t* each : {L"ANTHROPIC_MODEL=", L"ANTHROPIC_DEFAULT_OPUS_MODEL=", L"ANTHROPIC_DEFAULT_SONNET_MODEL=", L"ANTHROPIC_DEFAULT_HAIKU_MODEL=", L"ANTHROPIC_DEFAULT_FABLE_MODEL=", L"CLAUDE_CODE_SUBAGENT_MODEL="}) variables.push_back(each + name);
    return variables;
}

void ModelService::Leave(const std::string& conversation) {
    if (m_lines.erase(conversation) && m_port) m_process.SendLine(OneLine({{"do", "close"}, {"id", conversation}}));
}

ModelService::News ModelService::TakeNews(const std::string& conversation) {
    Update(); // what was said just before the end of the answer
    const auto found = m_news.find(conversation);
    if (found == m_news.end()) return {};
    News news = std::move(found->second);
    m_news.erase(found);
    return news;
}

} // namespace next
