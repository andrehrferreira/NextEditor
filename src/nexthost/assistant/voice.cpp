#include "nexthost/assistant/voice.h"
#include "agent/claude_link.h"
#include "nexthost/assistant/voice_files.h"
#include "nexthost/services/replies.h"
#include "nexthost/windows.h"
#include "settings/settings.h"
#include <algorithm>
#include <charconv>
#include <ctime>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

/// Seconds before it starts again after each fall. After the last one it stays closed.
constexpr double kWaits[] = {2, 8, 30};
/// Seconds after which a fall of before is forgotten.
constexpr double kRunsWell = 300;
/// Sound of the voice can still be in the room, or on its way to the microphone, this long after its end.
constexpr double kEcho = 0.5;
/// How long the person spoke, when it is not known: the name, and so many letters in a second.
constexpr double kSecondsOfName = 0.7, kLettersOfSecond = 15;
constexpr double kForgetsSpeech = 120; // seconds
constexpr size_t kLongestSaid = 300;   // bytes

double TextSeconds(const std::string& text) { return kSecondsOfName + static_cast<double>(text.size()) / kLettersOfSecond; }

} // namespace

bool IsQuietHour(std::string_view hours, int hour) {
    int from = -1, to = -1;
    const char* end = hours.data() + hours.size();
    const auto first = std::from_chars(hours.data(), hours.data() + hours.size(), from);
    if (first.ec != std::errc() || first.ptr == end || *first.ptr != '-') return false;
    const auto second = std::from_chars(first.ptr + 1, end, to);
    if (second.ec != std::errc() || second.ptr != end || from < 0 || from > 24 || to < 0 || to > 24) return false;
    return from <= to ? hour >= from && hour < to : hour >= from || hour < to;
}

std::string ShortToSay(const std::string& text) {
    if (text.size() <= kLongestSaid) return text;
    const std::string start = services::CutText(text, kLongestSaid);
    size_t end = 0;
    for (size_t i = 0; i + 1 < start.size(); ++i)
        if (std::string_view(".!?").contains(start[i]) && (start[i + 1] == ' ' || start[i + 1] == '\n')) end = i + 1;
    return end ? start.substr(0, end) : start.substr(0, start.rfind(' ')) + "…";
}

// ─── Its life ───────────────────────────────────────────────────────────────

void Voice::Close() {
    m_program.End();
    EndSpeech(SteadySeconds());
    m_state.clear(), m_heard.clear(), m_hearingAt = 0;
}

void Voice::Retry() { m_falls = 0, m_startsAt = 0; }

void Voice::Fall(double at) {
    EndSpeech(at);
    m_state.clear(), m_hearingAt = 0;
    if (at > m_startedAt + kRunsWell) m_falls = 0;
    if (m_falls < static_cast<int>(std::size(kWaits))) m_startsAt = at + kWaits[m_falls];
    ++m_falls;
}

std::string Voice::LookAt(HostBase& host, bool isOn, bool isMuted) {
    if (!isOn || host.SettingText("assistant.voice") == "Off") return Close(), "none";
    if (isMuted) return Close(), "muted";
    const VoicePrograms programs = host.Voice();
    std::error_code failed;
    if (programs.program.empty() || !std::filesystem::exists(programs.program, failed) || !HasVoiceFiles(programs)) return Close(), "missing";
    const std::string name = host.SettingText("assistant.name"), voice = host.SettingText("assistant.voice-name");
    if (std::exchange(m_startedWith, name + "\n" + voice) != name + "\n" + voice) Close(), Retry();
    if (m_program.IsRunning()) return m_state.empty() || m_state == "loading" ? "starting" : m_state;
    if (m_falls > static_cast<int>(std::size(kWaits))) return "stopped";
    if (SteadySeconds() < m_startsAt) return "starting";
    m_startedAt = SteadySeconds();
    m_program.Begin(host, {programs.program, programs.files, name.empty() ? "Jarvis" : name, voice, programs.sound});
    return "starting";
}

void Voice::Update(HostBase& host, bool isOn, bool isMuted) {
    if (std::exchange(m_settings, GetSettings().Version()) != GetSettings().Version()) Retry();
    bool hasEnded = false;
    for (const VoiceProgram::Line& line : m_program.Take(host, hasEnded)) Take(line);
    if (hasEnded) Fall(SteadySeconds());
    m_microphone = LookAt(host, isOn, isMuted);
    if (!m_program.IsRunning() && m_microphone != "starting" && m_microphone != "stopped") problem.clear();
}

// ─── What it hears ──────────────────────────────────────────────────────────

void Voice::Take(const VoiceProgram::Line& line) {
    const Json& told = line.told;
    if (const std::string state = TextOf(told, "state"); !state.empty()) {
        m_state = state == "loading" || state == "hearing" || state == "no-microphone" ? state : "listening";
        if (m_state != "loading") problem.clear();
        // The person speaks, so nobody talks over them.
        if (m_state == "hearing") m_hearingAt = line.at, Hush();
    }
    if (const Json& heard = PartOf(told, "heard"); heard.is_object() && !heard.empty()) TakeHeardLine(heard, line.at);
    if (told.contains("spoke") && told["spoke"].is_number_integer() && m_saying.erase(told["spoke"].get<long long>()) && m_saying.empty()) EndSpeech(line.at);
    if (const std::string wrong = TextOf(told, "problem"); !wrong.empty()) problem = services::CutText(wrong, kLongestSaid);
}

void Voice::TakeHeardLine(const Json& heard, double at) {
    Heard sentence{.text = TextOf(heard, "text"), .confidence = NumberOf(heard, "confidence")};
    const double endedAt = at - std::clamp(NumberOf(heard, "ms") / 1000.0, 0.0, 60.0), hearingAt = std::exchange(m_hearingAt, 0);
    sentence.beganAt = endedAt - TextSeconds(sentence.text);
    if (hearingAt) sentence.beganAt = std::min(sentence.beganAt, hearingAt);
    sentence.isOverSpeech = IsOverSpeech(sentence.beganAt, endedAt);
    if (!sentence.text.empty()) m_heard.push_back(std::move(sentence));
}

// ─── What it says ───────────────────────────────────────────────────────────

bool Voice::IsOverSpeech(double from, double to) const {
    return std::ranges::any_of(m_speeches, [&](const Speech& each) { return each.from <= to && (!each.to || from <= each.to + kEcho); });
}

void Voice::EndSpeech(double at) {
    m_saying.clear();
    if (!m_speeches.empty() && !m_speeches.back().to) m_speeches.back().to = at;
}

void Voice::Say(HostBase& host, const std::string& text) {
    if (!m_program.IsRunning() || m_state.empty() || m_state == "loading" || m_state == "hearing" || text.empty()) return;
    if (host.SettingText("assistant.voice") != "Listen and talk") return;
#ifdef _WIN32
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const int hour = now.wHour;
#else
    const std::time_t raw = std::time(nullptr);
    std::tm local{};
    localtime_r(&raw, &local);
    const int hour = local.tm_hour;
#endif
    if (IsQuietHour(host.SettingText("assistant.quiet"), hour)) return;
    if (!host.Setting("assistant.full-screen") && host.IsScreenTaken()) return;
    const double at = SteadySeconds();
    std::erase_if(m_speeches, [&](const Speech& each) { return each.to && each.to < at - kForgetsSpeech; });
    if (m_saying.empty()) m_speeches.push_back({at});
    m_saying.insert(++m_lastSaid);
    m_program.Tell({{"say", {{"id", m_lastSaid}, {"text", ShortToSay(text)}}}});
}

void Voice::Hush() {
    if (!m_saying.empty()) m_program.Tell({{"hush", true}}); // it tells "spoke" for each, and only then it is silent
}

} // namespace next
