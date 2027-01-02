#include "services_page/programs.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/secret_text.h"
#include "services_page/key_import.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <imgui.h>
#include <string_view>
#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>
#else
#include <sys/random.h>
#include <strings.h>
#endif

namespace next {
namespace {

constexpr std::string_view kTokenBegins = "sk-nexteditor-";

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

/// Six bits of chance in each letter. False when Windows gives none.
bool MakeToken(std::string& token) {
    constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::array<unsigned char, 43> random{};
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;
#else
    if (::getrandom(random.data(), random.size(), 0) != static_cast<ssize_t>(random.size())) return false;
#endif
    token.reserve(kTokenBegins.size() + random.size()); // or a copy stays behind when it grows
    token = kTokenBegins;
    for (const unsigned char byte : random) token += kLetters[byte % kLetters.size()];
#ifdef _WIN32
    SecureZeroMemory(random.data(), random.size());
#else
    ::explicit_bzero(random.data(), random.size());
#endif
    return true;
}

/// Beside the button of before while there is room, and below it in a narrow page.
void StayInRow(const char* icon, const char* text) {
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < TextButtonWidth(icon, text)) ImGui::NewLine();
}

/// Windows has one folder under every spelling of its letters.
bool IsSameFolder(const std::string& one, const std::string& other) {
#ifdef _WIN32
    return _stricmp(one.c_str(), other.c_str()) == 0;
#else
    return ::strcasecmp(one.c_str(), other.c_str()) == 0;
#endif
}

} // namespace

bool ProgramAccess::TakePress(const std::string& number) {
    if (number.empty() || number != m_said->press) return false;
    m_said->press.clear();
    return true;
}

Json ProgramAccess::State() const { return {{"isWaiting", m_said->isWaiting}, {"isCopied", m_said->isCopied}, {"problem", m_said->problem}}; }

void ProgramAccess::GiveToken(App& app, const std::string& folder) {
    if (IsAgentInput() || isDriven) return;
    m_said = std::make_shared<Said>();
    const auto token = std::make_shared<Wiped>();
    std::string sealed;
    if (MakeToken(token->text)) sealed = Seal(*token);
    if (sealed.empty()) return void(m_said->problem = "Windows could not make a token, so nothing changed");
    m_said->press = NewPress(), m_said->isWaiting = true;
    // The host has it before the clipboard does, so what the person pastes works.
    app.link.Ask("services.programs", {{"folder", folder}, {"press", m_said->press}, {"sealed", HexOf(sealed)}}, [&app, token, said = m_said](const Json&, const std::string& problem) {
        said->press.clear(), said->isWaiting = false, said->problem = problem;
        if (!problem.empty()) return;
        said->isCopied = app.host.CopySecret(token->text);
        if (!said->isCopied) said->problem = "Another program holds the clipboard, so the token did not get there. Press New token once more.";
    });
}

void ProgramAccess::TakeBack(App& app, const std::string& folder) {
    if (IsAgentInput() || isDriven) return;
    m_said = std::make_shared<Said>();
    m_said->isWaiting = true;
    app.link.Ask("services.programs", {{"folder", folder}}, [said = m_said](const Json&, const std::string& problem) { said->isWaiting = false, said->problem = problem; });
}

void ProgramAccess::DrawUse(const std::string& address) const {
    if (m_said->isCopied) Wrapped("The token is in the clipboard. Paste it now: it is shown nowhere, and it comes only once.", color::kGreen);
    Wrapped("Give your program these three:", color::kText);
    ImGui::Indent(Px(12));
    Wrapped("OPENAI_BASE_URL = " + address, color::kText);
    Wrapped("OPENAI_API_KEY = the token", color::kText);
    Wrapped("model = auto", color::kText);
    ImGui::Unindent(Px(12));
    Wrapped("Most programs made for OpenAI know the first two names. With auto, the first service of the list \"Opinion of another model\" that has credit answers. It works only on this computer, and only while NextEditor is open.", color::kMuted);
}

void ProgramAccess::Draw(App& app, const Json& known) {
    const std::string address = known.value("address", ""), problem = known.value("problem", "");
    const std::string folder = app.HasFolder() ? PathText(app.folder) : "";
    const Json projects = known.value("projects", Json::array());
    const auto here = std::ranges::find_if(projects, [&](const Json& each) { return IsSameFolder(each.get<std::string>(), folder); });
    const bool isOn = here != projects.end();
    ImGui::PushID("programs");
    ImGui::Spacing();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted("Programs that you write");
    ImGui::PopFont();
    Wrapped("A program of yours can ask a model too, without a key in it. It asks NextEditor, at an address on this computer and with a token of its project. You are asked before anything is paid, as with a session.", color::kMuted);
    if (!m_said->problem.empty()) Wrapped(m_said->problem, color::kGold);
    if (!problem.empty()) Wrapped(problem, color::kGold);
    ImGui::BeginDisabled(IsAgentInput() || isDriven);
    const bool canAsk = GetSettings().On("remote.enabled");
    if (!canAsk && !folder.empty()) {
        Wrapped("A new token needs the setting \"Let other programs control the editor\". With it off, NextEditor cannot make sure that it was you who pressed the button. You can turn it off again afterwards.", color::kGold);
        if (TextButton(icon::kPower, "Turn it on")) GetSettings().layers.editor["remote.enabled"] = true;
    }
    if (folder.empty()) Muted("Open the folder of a project first");
    ImGui::BeginDisabled(m_said->isWaiting);
    if (!folder.empty() && !isOn) {
        ImGui::BeginDisabled(!canAsk);
        if (TextButton(icon::kPlug, "Let this project ask")) GiveToken(app, folder);
        ImGui::EndDisabled();
    }
    if (isOn) {
        Wrapped("On for this project", color::kGreen);
        if (!address.empty()) DrawUse(address);
        ImGui::BeginDisabled(address.empty());
        if (TextButton(icon::kCopy, "Copy the address")) ImGui::SetClipboardText(address.c_str()), m_said->isCopied = false;
        ImGui::EndDisabled();
        StayInRow(icon::kRefreshCw, "New token");
        ImGui::BeginDisabled(!canAsk);
        if (TextButton(icon::kRefreshCw, "New token")) GiveToken(app, folder);
        ImGui::EndDisabled();
        Tooltip("The one of before stops working");
        StayInRow(icon::kPower, "Turn off");
        if (TextButton(icon::kPower, "Turn off")) TakeBack(app, here->get<std::string>());
    }
    if (projects.size() > (isOn ? 1u : 0u)) ImGui::Spacing(), Muted(isOn ? "Also on for" : "On for");
    for (const Json& each : projects) {
        const std::string project = each;
        if (IsSameFolder(project, folder)) continue;
        Wrapped(project, color::kText);
        ImGui::PushID(project.c_str());
        if (TextButton(icon::kPower, "Turn off")) TakeBack(app, project);
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::PopID();
}

} // namespace next
