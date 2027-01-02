#include "nexthost/phone/tailscale.h"
#include "agent/claude_link.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include "platform/piped_program.h"
#include "platform/process.h"
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <format>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kLookEvery = 60;
constexpr std::chrono::seconds kLooks{10}, kShares{30};
constexpr size_t kMostOutput = 4u << 20;

/// The one that is installed, or in a check only the one that the check gave.
fs::path FindTailscale(const std::string& given, bool isCheck) {
    if (!given.empty() || isCheck) return PathFrom(given);
    std::error_code failed;
    if (const wchar_t* programs = _wgetenv(L"ProgramFiles"))
        if (const fs::path file = fs::path(programs) / "Tailscale" / "tailscale.exe"; fs::exists(file, failed)) return file;
    return FindProgram(L"tailscale.exe");
}

/// What the program says within this time. It waits for the person when something is not allowed yet, so it is ended then.
std::string Ask(const fs::path& program, std::vector<std::string> arguments, std::chrono::seconds longest) {
    struct Said {
        std::mutex mutex;
        std::condition_variable isOver;
        std::string text;
        bool hasEnded = false;
    };
    const auto said = std::make_shared<Said>();
    PipedProgram running;
    running.Start({.find = [program, arguments]() mutable {
                       PipedProgram::Launch launch{.program = program, .arguments = arguments, .folder = program.parent_path(), .problem = ""};
                       if (program.extension() == ".py") launch.arguments.insert(launch.arguments.begin(), {"-X", "utf8", PathText(program)}), launch.program = FindPython();
                       return launch;
                   },
                   .read = [said](std::string_view text) {
                       const std::scoped_lock lock(said->mutex);
                       said->text += text;
                       return said->text.size() < kMostOutput;
                   },
                   .ended = [said](const std::string& problem) {
                       const std::scoped_lock lock(said->mutex);
                       if (!problem.empty()) said->text += "\n" + problem;
                       said->hasEnded = true;
                       said->isOver.notify_all();
                   }});
    running.CloseInput();
    std::unique_lock lock(said->mutex);
    said->isOver.wait_for(lock, longest, [&] { return said->hasEnded; });
    return said->text;
}

/// An answer in JSON, null when it is none. The program may have said something after it.
Json JsonIn(const std::string& text) {
    const size_t from = text.find('{'), to = text.rfind('}');
    return from == std::string::npos || to == std::string::npos || to < from ? Json() : Json::parse(text.substr(from, to - from + 1), nullptr, false);
}

std::string LinkIn(const std::string& text) {
    const size_t from = text.find("https://login.tailscale.com/");
    return from == std::string::npos ? "" : text.substr(from, text.find_first_of(" \t\r\n\"'", from) - from);
}

/// If it gives this port of this computer, and only that.
bool Gives(const Json& serve, const std::string& name, PhonePorts ports) {
    const Json& place = PartOf(PartOf(serve, "Web"), std::format("{}:{}", name, ports.outside).c_str());
    return TextOf(PartOf(PartOf(place, "Handlers"), "/"), "Proxy") == std::format("http://127.0.0.1:{}", ports.here);
}

Json LookNow(const fs::path& program, PhonePorts ports) {
    if (program.empty()) return {{"isInstalled", false}, {"problem", "Tailscale is not installed on this computer. Install it here and on the phone, and sign in with the same account"}};
    const Json status = JsonIn(Ask(program, {"status", "--json"}, kLooks));
    if (!status.is_object()) return {{"isInstalled", true}, {"problem", "Tailscale does not answer. Is it running?"}};
    const std::string state = TextOf(status, "BackendState");
    if (state != "Running") return {{"isInstalled", true}, {"problem", state == "NeedsLogin" ? "Tailscale is not signed in on this computer" : "Tailscale is off on this computer"}, {"canStart", true}};
    const Json& self = PartOf(status, "Self");
    std::string name = TextOf(self, "DNSName");
    while (name.ends_with('.')) name.pop_back();
    const std::string login = TextOf(PartOf(PartOf(status, "User"), std::to_string(static_cast<int64_t>(NumberOf(self, "UserID"))).c_str()), "LoginName");
    const Json& tags = PartOf(self, "Tags");
    if (name.empty()) return {{"isInstalled", true}, {"problem", "Turn on MagicDNS in your Tailscale settings, so that this computer has an address"}};
    if (login.empty() || (tags.is_array() && !tags.empty())) return {{"isInstalled", true}, {"problem", "This computer is tagged in Tailscale, so it belongs to no person. Sign in with your own account instead"}};
    return {{"isInstalled", true}, {"name", name}, {"login", login}, {"isShared", Gives(JsonIn(Ask(program, {"serve", "status", "--json"}, kLooks)), name, ports)}};
}

} // namespace

std::string Tailscale::Address(unsigned short port) const { return m_state.name.empty() || !port ? "" : std::format("https://{}:{}/", m_state.name, port); }

void Tailscale::Take(HostBase& host) {
    if (m_sharing) {
        try {
            if (const Json said = m_sharing(); !said.is_null()) m_state.link = TextOf(said, "link"), m_state.problem = TextOf(said, "problem"), m_sharing = nullptr, m_nextLook = 0;
        } catch (const std::exception& wrong) { m_state.problem = wrong.what(), m_sharing = nullptr, m_nextLook = 0; }
        m_isSharing = static_cast<bool>(m_sharing);
    }
    if (!m_looking) return;
    try {
        const Json now = m_looking();
        if (now.is_null()) return;
        const bool isShared = now.value("isShared", false);
        // What the last press brought stays until it is done: a look knows nothing of it.
        const std::string link = isShared ? "" : m_state.link, problem = TextOf(now, "problem").empty() && !isShared ? m_state.problem : TextOf(now, "problem");
        m_state = {now.value("isInstalled", false), now.value("canStart", false), TextOf(now, "name"), TextOf(now, "login"), isShared, problem, link};
    } catch (const std::exception& wrong) { host.Log(LogLevel::Warning, "phone", std::string("Tailscale was not understood: ") + wrong.what()); }
    m_looking = nullptr;
}

void Tailscale::Update(HostBase& host, PhonePorts ports, bool keeps) {
    const bool hasLooked = static_cast<bool>(m_looking);
    Take(host);
    // Only right after a look, so it is tried at most as often as that.
    if (ports.here && keeps && hasLooked && !m_looking && !m_sharing && !m_state.name.empty() && !m_state.isShared && m_state.link.empty()) return Share(host, ports, true);
    if (!ports.here || m_looking || m_sharing || SteadySeconds() < m_nextLook) return;
    m_nextLook = SteadySeconds() + kLookEvery;
    m_looking = InBackground(host, [program = FindTailscale(host.SettingText("phone.tailscale"), host.IsHidden()), ports] { return LookNow(program, ports); });
}

void Tailscale::Share(HostBase& host, PhonePorts ports, bool isOn) {
    if (m_sharing) throw std::runtime_error("Tailscale is still busy with the last press");
    m_state.problem.clear(), m_state.link.clear(), m_isSharing = true;
    m_sharing = InBackground(host, [program = FindTailscale(host.SettingText("phone.tailscale"), host.IsHidden()), ports, isOn]() -> Json {
        if (program.empty()) throw std::runtime_error("Tailscale is not installed on this computer");
        if (isOn && LookNow(program, ports).value("canStart", false)) {
            // Without more it only connects with what the person set before. Who is not signed in gets the page for that.
            if (const std::string link = LinkIn(Ask(program, {"up"}, kShares)); !link.empty()) return {{"link", link}, {"problem", "Sign in to Tailscale on its page, then share again"}};
        }
        const std::string place = std::format("--https={}", ports.outside);
        const std::string said = isOn ? Ask(program, {"serve", "--bg", "--yes", place, std::format("http://127.0.0.1:{}", ports.here)}, kShares) : Ask(program, {"serve", place, "off"}, kShares);
        const std::string link = LinkIn(said);
        if (!link.empty()) return {{"link", link}, {"problem", "Tailscale needs HTTPS turned on once. Open Tailscale, allow it, then share again"}};
        const Json now = LookNow(program, ports);
        if (now.value("isShared", false) == isOn) return Json::object();
        return {{"problem", TextOf(now, "problem").empty() ? "Tailscale could not share the page: " + said.substr(0, 300) : TextOf(now, "problem")}};
    });
}

} // namespace next
