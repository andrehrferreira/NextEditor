#include "services_page/key_import.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/secret_text.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

namespace next {
namespace {

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

std::string Joined(const Json& names) {
    std::string all;
    for (const Json& name : names) all += (all.empty() ? "" : ", ") + name.get<std::string>();
    return all;
}

std::string Counted(int count, const char* one, const char* more) { return std::format("{} {}", count, count == 1 ? one : more); }

} // namespace

std::string NewPress() {
    std::array<unsigned char, 32> random{};
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return "";
#else
    if (::getrandom(random.data(), random.size(), 0) != static_cast<ssize_t>(random.size())) return "";
#endif
    return HexOf({reinterpret_cast<const char*>(random.data()), random.size()});
}

void KeyImport::Open(const App& app) {
    if (m_folder.empty() && app.HasFolder()) m_folder = PathText(app.folder);
    m_isOpen = true;
}

bool KeyImport::TakePress(const std::string& number) {
    if (number.empty() || number != m_said->press) return false;
    m_said->press.clear();
    return true;
}

Json KeyImport::State() const {
    if (!m_isOpen) return {};
    return {{"folder", m_folder}, {"isWaiting", m_said->isWaiting}, {"problem", m_said->problem}, {"found", m_said->found}, {"kept", m_said->kept}, {"ticked", m_ticked}};
}

void KeyImport::Look(App& app) {
    if (IsAgentInput() || isDriven) return;
    m_said = std::make_shared<Said>();
    m_ticked.clear();
    m_looked = m_folder;
    m_said->press = NewPress(), m_said->isWaiting = true;
    app.link.Ask("services.look", {{"folder", m_looked}, {"press", m_said->press}}, [said = m_said](const Json& answer, const std::string& problem) {
        said->press.clear(), said->isWaiting = false, said->problem = problem;
        if (problem.empty()) said->found = answer, said->isNew = true;
    });
}

void KeyImport::Bring(App& app) {
    if (IsAgentInput() || isDriven) return;
    Json keys = Json::array();
    for (const auto& [service, index] : m_ticked) {
        const Json& find = m_said->found["keys"][index];
        keys.push_back({{"service", service}, {"file", find["file"]}, {"variable", find["variable"]}});
    }
    m_said->press = NewPress(), m_said->isWaiting = true, m_said->problem.clear();
    app.link.Ask("services.import", {{"folder", m_looked}, {"press", m_said->press}, {"keys", std::move(keys)}}, [said = m_said](const Json& answer, const std::string& problem) {
        said->press.clear(), said->isWaiting = false, said->problem = problem;
        if (problem.empty()) said->kept = answer, said->found = Json();
    });
}

void KeyImport::TickFirst() {
    m_said->isNew = false;
    const Json& keys = m_said->found["keys"];
    for (size_t first = 0; first < keys.size(); ++first) {
        const std::string service = keys[first]["service"];
        const bool isMeant = std::ranges::all_of(keys, [&](const Json& each) { return each["service"] != service || (each["same"] == first && !each["hasKey"].get<bool>() && !each["isOfServer"].get<bool>()); });
        if (isMeant) m_ticked[service] = first;
    }
}

void KeyImport::Draw(App& app) {
    if (const std::optional<std::filesystem::path> folder = m_picking.Take(); folder && !folder->empty()) m_folder = PathText(*folder);
    if (m_said->isNew) TickFirst();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted("Keys from .env files");
    ImGui::PopFont();
    Wrapped("The editor looks for .env files in the folder that you choose and three levels below it. You see the names of what it finds, never a key, and only what you tick comes. The files are read and never changed.", color::kMuted);
    ImGui::Spacing();
    ImGui::BeginDisabled(IsAgentInput() || isDriven);
    const bool canAsk = GetSettings().On("remote.enabled"), isShut = m_said->isWaiting || !canAsk;
    if (!canAsk) {
        Wrapped("First turn on the setting \"Let other programs control the editor\". A program of the editor reads the files, and with the setting off it cannot ask this window if it was you who pressed the button. You can turn it off again when the keys are here.", color::kGold);
        if (TextButton(icon::kPower, "Turn it on", true)) GetSettings().layers.editor["remote.enabled"] = true;
        ImGui::Spacing();
    }
    DrawFolder(app, isShut);
    ImGui::BeginDisabled(isShut);
    if (m_said->isWaiting) Muted(m_said->found.is_null() ? "Looking..." : "Bringing the keys...");
    else if (!m_said->problem.empty()) Wrapped(m_said->problem, color::kGold);
    const std::shared_ptr<Said> said = m_said; // a new look may begin while it is drawn
    if (said->found.is_object()) DrawFound(app);
    if (said->kept.is_object()) {
        if (!said->kept["kept"].empty()) {
            Wrapped("Keys kept: " + Joined(said->kept["kept"]), color::kGreen);
            Wrapped("The keys are still in the .env files too. Take them out there if no program of yours needs them.", color::kMuted);
        }
        for (const Json& problem : said->kept["problems"]) Wrapped(problem.get<std::string>(), color::kGold);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
}

void KeyImport::DrawFolder(App& app, bool isShut) {
    ImGui::BeginDisabled(isShut);
    Muted("Folder");
    ImGui::SetNextItemWidth(-1);
    const bool isEntered = ImGui::InputText("##env-folder", &m_folder, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(m_picking.IsWorking());
    if (TextButton(icon::kFolderOpen, "Choose folder")) app.host.PickFolder(m_picking);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_folder.empty());
    if (TextButton(icon::kSearch, "Look for keys", m_said->found.is_null() && m_said->kept.is_null()) || (isEntered && !m_folder.empty())) Look(app);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TextButton(icon::kArrowLeft, "Back")) {
        m_said = std::make_shared<Said>(); // so a press that waits is worth nothing
        m_ticked.clear();
        m_isOpen = false;
    }
    ImGui::Spacing();
}

void KeyImport::DrawFound(App& app) {
    const Json& found = m_said->found;
    const Json& keys = found["keys"];
    if (keys.empty()) Wrapped("Found no key of a service of this page", color::kText);
    // One service after the other, in the order of the first find of each.
    for (size_t first = 0; first < keys.size(); ++first)
        if (std::none_of(keys.begin(), keys.begin() + static_cast<std::ptrdiff_t>(first), [&](const Json& each) { return each["service"] == keys[first]["service"]; })) DrawService(first);
    std::string counts = Counted(found.value("files", 0), "file read", "files read");
    if (const int others = found.value("others", 0)) counts += ". " + Counted(others, "other variable is", "other variables are") + " no key of a service here";
    if (const int without = found.value("withoutKey", 0)) counts += ". " + Counted(without, "variable of a service is", "variables of services are") + " empty or an example";
    Wrapped(counts, color::kFaint);
    if (found.value("isCut", false)) Wrapped("There is more than the editor looks at. Choose a folder further in for the rest.", color::kGold);
    if (keys.empty()) return;
    ImGui::Spacing();
    ImGui::BeginDisabled(m_ticked.empty());
    const std::string text = m_ticked.empty() ? "Tick the keys that come" : "Bring " + Counted(static_cast<int>(m_ticked.size()), "key", "keys");
    if (TextButton(icon::kKey, text.c_str(), !m_ticked.empty())) Bring(app);
    ImGui::EndDisabled();
}

void KeyImport::DrawService(size_t first) {
    const Json& keys = m_said->found["keys"];
    const std::string service = keys[first]["service"];
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(keys[first]["name"].get<std::string>().c_str());
    ImGui::PopFont();
    if (keys[first]["hasKey"].get<bool>()) {
        ImGui::SameLine();
        Tinted("has a key, which the new one replaces", color::kGold);
    }
    for (size_t index = first; index < keys.size(); ++index) {
        const Json& find = keys[index];
        if (find["service"] != service) continue;
        const auto ticked = m_ticked.find(service);
        bool isTicked = ticked != m_ticked.end() && ticked->second == index;
        if (Checkbox(std::format("{}##{}", find["variable"].get<std::string>(), index).c_str(), &isTicked)) {
            if (isTicked) m_ticked[service] = index; // the one of before does not come then
            else m_ticked.erase(service);
        }
        ImGui::SameLine();
        std::string about = find["file"];
        if (const size_t same = find["same"]; same != index) about += std::format(" · the same key as in {}", keys[same]["file"].get<std::string>());
        if (find["isOfServer"].get<bool>()) about += " · its name says that a server uses it";
        Wrapped(about, color::kMuted);
    }
    ImGui::Spacing();
}

} // namespace next
