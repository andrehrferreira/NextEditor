#include "agent/servers_page.h"
#include "agent/assistant.h"
#include "agent/claude_link.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/crash_report.h"
#include "platform/host.h"
#include "platform/secret_text.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/secret_field.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstring>
#endif

#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

#ifndef _WIN32
inline void SecureZeroMemory(void* ptr, size_t size) {
    if (ptr && size) ::explicit_bzero(ptr, size);
}
#endif

/// Who gets a server: the name that Claude Code has for it, and what people read.
struct Scope {
    const char* id;
    const char* name;
    /// After "added" or "removed".
    const char* words;
};
constexpr Scope kScopes[] = {{"local", "This project, only for me", "for you in this project"}, {"project", "This project, for everyone", "for everyone in this project"}, {"user", "All my projects", "for all your projects"}};
constexpr int kForEveryone = 1;
/// Claude Code needs a second or two. After this many it is ended.
constexpr double kLongest = 60;
constexpr int kLooks = 20;
constexpr double kLookEvery = 1.5;

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kSmallText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

const Scope* ScopeOf(const std::string& id) {
    const auto found = std::ranges::find_if(kScopes, [&](const Scope& each) { return id == each.id; });
    return found == std::end(kScopes) ? nullptr : &*found;
}

/// Words between spaces. Between double quotes a space belongs to the word, and "\" is a letter as any other, as in a path.
std::vector<std::string> WordsOf(const std::string& text) {
    std::vector<std::string> words;
    bool isInside = false, isQuoted = false;
    for (const char letter : text) {
        if (!isQuoted && (letter == ' ' || letter == '\t')) {
            isInside = false;
            continue;
        }
        if (!isInside) words.emplace_back(), isInside = true;
        if (letter == '"') isQuoted = !isQuoted;
        else words.back() += letter;
    }
    return words;
}

/// Text for JSON, put into one that has room for it, so that no copy of a key is left behind.
void AppendJson(Wiped& to, std::string_view text) {
    constexpr const char* kDigits = "0123456789abcdef";
    to.text += '"';
    for (const char letter : text) {
        if (letter == '"' || letter == '\\') to.text += '\\';
        if (const auto code = static_cast<unsigned char>(letter); code < ' ') to.text += "\\u00", to.text += kDigits[code >> 4], to.text += kDigits[code & 15];
        else to.text += letter;
    }
    to.text += '"';
}

std::string TokensText(double tokens) { return tokens >= 1000 ? std::format("{:.0f}k", tokens / 1000) : std::format("{:.0f}", tokens); }

/// The next one goes beside the last one, or under it when a narrow panel has no room for its text.
void BesideIfFits(const std::string& text, float padding = 0) {
    const float end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(text.c_str()).x + padding <= end) ImGui::SameLine();
}

/// A field with its name over it, as wide as the page.
bool TextField(const char* name, const char* id, const char* hint, std::string& text) {
    Tinted(name, color::kMuted);
    ImGui::SetNextItemWidth(-1);
    return ImGui::InputTextWithHint(id, hint, &text);
}

} // namespace

ServersPage::ServersPage() = default;
ServersPage::~ServersPage() {
    if (m_form) CloseForm();
}

void ServersPage::Open(App& app, Assistant& assistant) {
    if (!m_isChanging) m_news.clear(), m_problem.clear(), m_waitsForStart = false;
    m_leaving.clear();
    Look(app, assistant);
}

void ServersPage::Look(App& app, Assistant& assistant) {
    m_looks = kLooks, m_nextLook = ImGui::GetTime() + kLookEvery;
    m_given.Look();
    if (!assistant.MustAskTrust(assistant.Active())) assistant.Active().AskServers(app);
}

bool ServersPage::TypesSecret() const { return m_form && m_formSeen + 1 >= ImGui::GetFrameCount(); }

// ─── The form ───────────────────────────────────────────────────────────────

void ServersPage::CloseForm() {
    SecureZeroMemory(&m_form->values, sizeof m_form->values);
    if (ImGui::GetCurrentContext())
        for (const unsigned field : m_form->fields)
            if (field) WipeField(field);
    ClearInCrash(2, nullptr, 0);
    m_form.reset();
}

void ServersPage::TakeOutValue(size_t index) {
    Form& form = *m_form;
    for (const unsigned field : form.fields)
        if (field) WipeField(field); // the rows after it move, and ImGui would put the text of one into another
    std::move(form.values.begin() + static_cast<std::ptrdiff_t>(index) + 1, form.values.end(), form.values.begin() + static_cast<std::ptrdiff_t>(index));
    SecureZeroMemory(form.values.back().data(), form.values.back().size());
    form.names.erase(form.names.begin() + static_cast<std::ptrdiff_t>(index));
}

/// What is missing, empty when it can be added.
std::string ServersPage::WhyNot() const {
    const Form& form = *m_form;
    const auto isPlain = [](unsigned char letter) { return std::isalnum(letter) || letter == '-' || letter == '_'; };
    if (form.name.empty()) return "Give the server a name";
    if (!std::ranges::all_of(form.name, isPlain) || !std::isalnum(static_cast<unsigned char>(form.name[0]))) return "The name has only letters, numbers, - and _, and begins with a letter or a number";
    if (form.name == "nexteditor") return "The editor has this name already. Take another one";
    if (form.isProgram && WordsOf(form.command).empty()) return "Say which program it is";
    if (!form.isProgram && !form.address.starts_with("https://") && !form.address.starts_with("http://")) return "The address begins with https:// or http://";
    for (size_t i = 0; i < form.names.size(); ++i) {
        if (form.names[i].empty()) return form.isProgram ? "A variable has no name" : "A header has no name";
        if (std::ranges::count(form.names, form.names[i]) > 1) return form.names[i] + " is there twice";
        if (!form.values[i][0]) return form.names[i] + " has no value";
    }
    return "";
}

void ServersPage::Add(App& app, Assistant& assistant) {
    Form& form = *m_form;
    m_news.clear();
    m_problem = WhyNot();
    if (!m_problem.empty()) return;
    // Its values can be keys, and other programs can read the command line of a process. So all of it goes through the input.
    Wiped json;
    json.text.reserve(6 * (sizeof form.values + form.command.size() + form.arguments.size() + form.address.size()) + 4096);
    if (form.isProgram) {
        json.text += "{\"type\":\"stdio\",\"command\":";
        std::string command = form.command;
        std::erase(command, '"'); // as a path is copied from Windows
        AppendJson(json, command);
        json.text += ",\"args\":[";
        const std::vector<std::string> words = WordsOf(form.arguments);
        for (size_t i = 0; i < words.size(); ++i) json.text += i ? "," : "", AppendJson(json, words[i]);
        json.text += "],\"env\":{";
    } else {
        json.text += form.isSse ? "{\"type\":\"sse\",\"url\":" : "{\"type\":\"http\",\"url\":";
        AppendJson(json, form.address);
        json.text += ",\"headers\":{";
    }
    for (size_t i = 0; i < form.names.size(); ++i) {
        json.text += i ? "," : "";
        AppendJson(json, form.names[i]);
        json.text += ':';
        AppendJson(json, form.values[i].data());
    }
    json.text += "}}\n";
    const Scope& scope = kScopes[form.scope];
    Conversation& tab = assistant.Active();
    m_isChanging = StartServerChange(m_change, assistant.shared.program, tab.GoesOnWith().folder, tab.Folder(), {"add-json", "-s", scope.id, "--", form.name, "-"});
    if (!m_isChanging) return void(m_problem = "Claude Code could not be started");
    m_change.SendAllAndClose(json.text);
    m_isAdding = true, m_does = std::format("{} was added {}", form.name, scope.words), m_changed = &tab, m_said.clear(), m_changeUntil = ImGui::GetTime() + kLongest;
    app.host.Wake();
}

void ServersPage::Remove(App& app, Assistant& assistant, const ServerState& server) {
    m_news.clear(), m_problem.clear(), m_leaving.clear();
    const Scope* scope = ScopeOf(server.scope);
    Conversation& tab = assistant.Active();
    m_isChanging = scope && StartServerChange(m_change, assistant.shared.program, tab.GoesOnWith().folder, tab.Folder(), {"remove", "-s", scope->id, "--", server.name});
    if (!m_isChanging) return void(m_problem = "Claude Code could not be started");
    m_isAdding = false, m_does = std::format("{} was removed {}", server.name, scope->words), m_changed = &tab, m_said.clear(), m_changeUntil = ImGui::GetTime() + kLongest;
    app.host.Wake();
}

/// Claude Code ended. What it says goes on the page and never to the log, and without the values of the form, which an error could repeat.
void ServersPage::End(App& app, Assistant& assistant) {
    m_isChanging = false;
    if (const unsigned long code = m_change.ExitCode(); code != 0) {
        if (m_form)
            for (const auto& value : m_form->values)
                for (size_t at; value[0] && (at = m_said.find(value.data())) != std::string::npos;) m_said.replace(at, std::string_view(value.data()).size(), "(hidden)");
        m_problem = m_said.empty() ? std::format("Claude Code ended with the code {} and said nothing", code) : m_said;
        SecureZeroMemory(m_said.data(), m_said.size()), m_said.clear();
        return;
    }
    m_said.clear();
    if (m_isAdding && m_form) CloseForm();
    app.Log(LogLevel::Info, "Agent", "The MCP server " + m_does);
    m_news = m_does + ".";
    Conversation& tab = assistant.Active();
    // Nothing was said yet, so a new start costs nothing.
    m_waitsForStart = !(&tab == m_changed && tab.IsNew() && !tab.IsWorking());
    if (!m_waitsForStart) tab.Rest(), Look(app, assistant);
}

void ServersPage::Update(App& app, Assistant& assistant, bool isShown) {
    if (m_isChanging) {
        app.host.Wake();
        const bool isAlive = m_change.IsRunning(); // before the last lines are read
        for (const std::string& line : m_change.ReadLines()) m_said += (m_said.empty() ? "" : "\n") + line;
        if (!isAlive) End(app, assistant);
        else if (ImGui::GetTime() > m_changeUntil) m_change.Kill(), m_isChanging = false, m_said.clear(), m_problem = "Claude Code did not answer. Look again to see if the change is there";
    }
    if (!isShown && m_form && !m_isChanging) CloseForm();
    if (isShown && GivenList::IsFor(assistant.Active())) m_given.Update(app, assistant);
    if (!isShown || m_looks <= 0 || !std::ranges::contains(assistant.Active().Servers(), "pending", &ServerState::state)) return;
    app.host.Wake();
    if (ImGui::GetTime() < m_nextLook) return;
    --m_looks, m_nextLook = ImGui::GetTime() + kLookEvery;
    if (!assistant.MustAskTrust(assistant.Active())) assistant.Active().AskServers(app);
}

// ─── What is drawn ──────────────────────────────────────────────────────────

void ServersPage::DrawValues() {
    Form& form = *m_form;
    Tinted(form.isProgram ? "Variables" : "Headers", color::kMuted);
    const float width = ImGui::GetContentRegionAvail().x, gap = Px(metric::kGap), out = Px(metric::kAction);
    for (size_t i = 0; i < form.names.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth((width - out - 2 * gap) * 0.45f);
        ImGui::InputTextWithHint("##value-name", form.isProgram ? "API_KEY" : "Authorization", &form.names[i]);
        ImGui::SameLine(0, gap);
        ImGui::SetNextItemWidth(width - out - gap - (ImGui::GetCursorPosX() - ImGui::GetCursorStartPos().x));
        ImGui::InputTextWithHint("##value", "Its value, hidden", form.values[i].data(), form.values[i].size(), ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_Password);
        form.fields[i] = ImGui::GetItemID();
        if (const ImGuiInputTextState& state = GImGui->InputTextState; state.ID == form.fields[i]) ClearInCrash(1, state.TextA.Data, static_cast<size_t>(state.TextA.Capacity));
        if (ImGui::IsItemDeactivated()) WipeField(form.fields[i]);
        ImGui::SameLine(0, gap);
        const bool isOut = IconButton("take-out", icon::kX, "Take this line out");
        ImGui::PopID();
        if (isOut) return TakeOutValue(i);
    }
    if (form.names.size() < kMostValues && TextButton(icon::kPlus, form.isProgram ? "Add a variable" : "Add a header")) form.names.emplace_back();
    if (form.names.empty()) return;
    Wrapped("The editor keeps no value. Claude Code writes it as plain text in its own file.", color::kMuted);
    if (form.scope == kForEveryone) Wrapped("Everyone who has the project can read it. Write ${NAME} in the place of a key, and each person sets that variable.", color::kGold);
}

void ServersPage::DrawForm(App& app, Assistant& assistant) {
    Form& form = *m_form;
    m_formSeen = ImGui::GetFrameCount();
    ClearInCrash(2, &form.values, sizeof form.values);
    ImGui::SeparatorText("Another server");
    ImGui::BeginDisabled(m_isChanging);
    const FieldRow field;
    form.isProgram = TabRow("kind", form.isProgram ? 0 : 1, {"A program", "An address"}) == 0;
    TextField("Name", "##server-name", "A short name, such as weather", form.name);
    if (form.isProgram) {
        TextField("Program", "##server-command", "npx, python or the path of a program", form.command);
        TextField("Arguments", "##server-arguments", "-y @example/weather \"one with spaces\"", form.arguments);
    } else {
        TextField("Address", "##server-address", "https://example.com/mcp", form.address);
        Checkbox("It is of the older kind, SSE", &form.isSse);
    }
    Tinted("Who gets it", color::kMuted);
    ImGui::SetNextItemWidth(-1);
    const bool isOpen = BeginSelect("##server-scope", kScopes[form.scope].name);
    NameItem("Who gets it");
    if (isOpen) {
        for (int i = 0; i < static_cast<int>(std::size(kScopes)); ++i)
            if (MenuEntry(kScopes[i].name, nullptr, nullptr, form.scope == i)) form.scope = i;
        ImGui::EndCombo();
    }
    DrawValues();
    ImGui::Spacing();
    // A server is a program that starts by itself from then on, so only the person adds one.
    ImGui::BeginDisabled(IsAgentInput());
    const bool isAdded = TextButton(icon::kPlus, m_isChanging ? "Adding..." : "Add", true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool isCancelled = TextButton(icon::kX, "Cancel");
    ImGui::EndDisabled();
    if (assistant.shared.accounts.All().size() > 1) Wrapped("It belongs to the account " + assistant.Active().GoesOnWith().name + ".", color::kMuted);
    if (isCancelled) return m_problem.clear(), CloseForm();
    if (isAdded) Add(app, assistant);
}

/// What the last change did, and what this conversation needs to know it.
void ServersPage::DrawNews(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    if (!m_problem.empty()) Wrapped(m_problem, color::kGold);
    if (!m_problem.empty() && m_problem != m_shownProblem) ImGui::SetScrollHereY(1); // under a long form it would be out of sight
    m_shownProblem = m_problem;
    if (m_news.empty()) return;
    Wrapped(m_news, color::kGreen);
    if (!m_waitsForStart) return;
    const std::string much = tab.Context().used > 0 ? std::format("about {} tokens", TokensText(tab.Context().used)) : "all that was said";
    Wrapped("This conversation knows it after a new start. Its next message then reads " + much + " again, at the full price.", color::kMuted);
    const bool isBusy = tab.IsWorking() || tab.Lines().HasAgentAtWork();
    ImGui::BeginDisabled(isBusy);
    if (TextButton(icon::kRotateCcw, "Start this one again")) tab.Rest(), m_waitsForStart = false, Look(app, assistant);
    ImGui::EndDisabled();
    if (isBusy) Wrapped("Wait until its work ends.", color::kMuted);
}

void ServersPage::DrawOne(App& app, Assistant& assistant, const ServerState& server) {
    Conversation& tab = assistant.Active();
    const bool isOn = server.state != "disabled", isGood = server.state == "connected", isBad = server.state == "failed" || server.state == "needs-auth";
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(server.name.c_str());
    ImGui::PopFont();
    const std::string state = server.state == "needs-auth" ? "needs a login" : server.state;
    BesideIfFits(state);
    Tinted(state.c_str(), isGood ? color::kGreen : isBad ? color::kGold : color::kFaint);
    const Scope* scope = tab.ProviderId() == "claude" ? ScopeOf(server.scope) : nullptr;
    if (scope) Wrapped(scope->name, color::kMuted);
    if (server.state == "needs-auth") Wrapped("Log in with /mcp, in Claude Code in a terminal.", color::kMuted);
    if (!server.problem.empty()) Wrapped(server.problem, color::kRed);
    if (server.name == "nexteditor") return;
    if (scope && m_leaving == server.name) {
        Wrapped(std::format("Remove {} {}? Claude Code forgets it and its keys.", server.name, scope->words), color::kGold);
        ImGui::BeginDisabled(IsAgentInput() || m_isChanging);
        const bool isRemoved = TextButton(icon::kTrash2, "Remove");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (TextButton(icon::kX, "Keep it")) m_leaving.clear();
        if (isRemoved) Remove(app, assistant, server);
        return;
    }
    const float padding = 2 * Px(8); // of FieldRow, which each button has
    if (TextButton(isOn ? icon::kEyeOff : icon::kEye, isOn ? "Turn off" : "Turn on")) tab.ChangeServer(server.name, !isOn), Look(app, assistant);
    if (isOn) {
        BesideIfFits(Labeled(icon::kRefreshCw, "Connect again"), padding);
        if (TextButton(icon::kRefreshCw, "Connect again")) tab.ReconnectServer(server.name), Look(app, assistant);
    }
    if (!scope) return;
    BesideIfFits(Labeled(icon::kTrash2, "Remove..."), padding);
    ImGui::BeginDisabled(m_isChanging);
    if (TextButton(icon::kTrash2, "Remove...")) m_leaving = server.name;
    ImGui::EndDisabled();
}

void ServersPage::Draw(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##servers", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const bool isCodex = tab.ProviderId() == "codex";
    Wrapped(isCodex ? "Programs that give the agent more tools. Codex does not get the one of the editor, and those in its own settings are not listed here." : "Programs that give the agent more tools. The one of the editor is always there.", color::kMuted);
    if (const std::string why = tab.ProviderId() == "antigravity" ? assistant.shared.WhyNoAgyCommands() : ""; !why.empty()) Wrapped("The other ones are listed " + why + ".", color::kMuted);
    if (TextButton(icon::kRefreshCw, "Look again")) Look(app, assistant);
    if (tab.ProviderId() == "claude" && !m_form) {
        ImGui::SameLine();
        ImGui::BeginDisabled(m_isChanging);
        if (TextButton(icon::kPlus, "Add a server")) m_form = std::make_unique<Form>(), m_news.clear(), m_problem.clear(), m_leaving.clear();
        ImGui::EndDisabled();
    }
    if (m_form) DrawForm(app, assistant);
    DrawNews(app, assistant);
    if (m_isChanging && !m_isAdding) Muted("Removing...");
    ImGui::Spacing();
    if (tab.Servers().empty() && !isCodex) Muted("Loading MCP servers...");
    m_shownServers.clear();
    // A copy, because a button can ask for the list again.
    for (const ServerState& server : std::vector(tab.Servers())) {
        m_shownServers += std::format("{}{}", m_shownServers.empty() ? "" : ",", Quoted(server.name + ": " + server.state));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(10), Px(metric::kMargin)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kLargeCorner));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
        ImGui::BeginChild(server.name.c_str(), {ImGui::GetContentRegionAvail().x, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        DrawOne(app, assistant, server);
        ImGui::EndChild();
    }
    if (tab.ProviderId() == "claude" && !assistant.shared.InstalledProviders().empty()) Wrapped("An agent of another maker uses one only after you turn it on, on this page in a conversation with it.", color::kMuted);
    if (!GivenList::IsFor(tab)) return ImGui::EndChild();
    if (std::optional<GivenList::Change> change = m_given.Draw(assistant)) {
        m_problem.clear(), m_news = std::move(change->news), m_waitsForStart = change->needsStart && !(tab.IsNew() && !tab.IsWorking());
        if (change->needsStart && !m_waitsForStart) tab.Rest(); // nothing was said yet, so a new start costs nothing
    }
    ImGui::EndChild();
}

std::string ServersPage::State() const {
    return std::format("{{\"hasForm\":{},\"values\":{},\"isChanging\":{},\"asks\":{},\"news\":{},\"problem\":{},\"waits\":{},\"servers\":[{}],\"given\":{}}}", m_form != nullptr, m_form ? m_form->names.size() : 0, m_isChanging, Quoted(m_leaving), Quoted(m_news), Quoted(m_problem), m_waitsForStart, m_shownServers, m_given.State());
}

} // namespace next
