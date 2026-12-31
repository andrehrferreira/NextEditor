#include "agent/question_box.h"
#include "agent/agent_words.h"
#include "agent/draw_entries.h"
#include "agent/draw_markdown.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <span>

namespace next {
namespace {

constexpr float kPadding = 10;
constexpr float kMostDetail = 240;
/// Lines of a change that the state of the window tells.
constexpr size_t kMostTold = 200;
/// From this width on the preview of an option is beside the options, and they take this part of it.
constexpr float kBesideFrom = 560;
constexpr float kOptionsPart = 0.4f;
constexpr float kLeastPreview = 84;
constexpr float kMostPreview = 360;
/// What is under the preview: the button and the line about Esc.
constexpr float kUnderPreview = 90;
/// A key that was on its way to a message does not answer a question that appeared meanwhile.
constexpr double kDeafFor = 0.4;
constexpr ImU32 kEdge = brand::kViolet;
constexpr ImU32 kBox = IM_COL32(37, 38, 39, 255);
constexpr ImU32 kPreviewBox = IM_COL32(31, 32, 33, 255);

bool IsShell(const std::string& tool) { return tool == "Bash" || tool == "PowerShell"; }

Json ModeRule(const char* mode) { return Json::array({{{"type", "setMode"}, {"mode", mode}, {"destination", "session"}}}); }

/// "Bash(npm test:*)" for each thing that the rules allow.
std::string NamesOf(const App& app, const Json& rule) {
    std::string names;
    for (const Json& each : PartOf(rule, "rules")) {
        const std::string tool = TextOf(each, "toolName"), content = TextOf(each, "ruleContent");
        std::string name = !content.empty() ? content : IsOwnTool(tool) ? "\"" + DescribeUse(app, tool, Json::object()).title + "\"" : tool;
        if (tool.starts_with("mcp__") && !IsOwnTool(tool)) name = tool.substr(5, tool.rfind("__") - 5) + ": " + tool.substr(tool.rfind("__") + 2);
        names += (names.empty() ? "" : ", ") + name;
    }
    return names;
}

/// What the second answer allows, in words. Empty when Claude Code gave no rule.
std::string RulesText(const App& app, const Json& rules) {
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() ? "Yes, and " : ", and ") + part; };
    for (const Json& rule : rules) {
        const std::string type = TextOf(rule, "type"), to = TextOf(rule, "destination");
        const char* where = to == "session" ? " during this session" : to == "userSettings" ? " in any project" : " in this project";
        if (type == "setMode") return TextOf(rule, "mode") == "acceptEdits" ? "Yes, allow all edits this session" : "Yes, and go on in the mode " + TextOf(rule, "mode");
        if (type == "addRules") add("don't ask again for " + NamesOf(app, rule) + where);
        if (type == "addDirectories") {
            std::string folders;
            for (const Json& folder : PartOf(rule, "directories")) folders += (folders.empty() ? "" : ", ") + (folder.is_string() ? folder.get<std::string>() : "");
            add("allow the folder " + folders + where);
        }
    }
    return text;
}

int PressedNumber() {
    for (int i = 0; i < 9; ++i)
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false) || ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_Keypad1 + i), false)) return i;
    return -1;
}

/// The keys that move in the list, taken from the rest of the window.
bool TakeKey(ImGuiKey key) {
    const bool isPressed = ImGui::IsKeyPressed(key);
    ImGui::SetKeyOwner(key, ImGui::GetID("##question"), ImGuiInputFlags_LockThisFrame);
    return isPressed;
}

/// A row with its number at the left. The text goes on in more lines when it is long.
bool Row(int number, const std::string& text, const std::string& detail, bool isMarked, const char* sign, float width) {
    const float left = ImGui::GetCursorPosX(), start = Px(metric::kMargin + 18 + (*sign ? 22 : 0)), wrap = width - start - Px(metric::kMargin);
    PushText(nullptr, metric::kSmallText);
    const float small = detail.empty() ? 0 : ImGui::CalcTextSize(detail.c_str(), nullptr, false, wrap).y + Px(2);
    ImGui::PopFont();
    const float tall = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap).y, height = tall + small + Px(10);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::PushID(number);
    const bool pressed = ImGui::InvisibleButton("##row", {width, height});
    NameItem(text);
    const bool isOver = ImGui::IsItemHovered();
    ImGui::PopID();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (isMarked || isOver) draw->AddRectFilled(from, {from.x + width, from.y + height}, isMarked ? color::kSelection : color::kHover, Px(metric::kSmallCorner));
    const float y = from.y + Px(5);
    draw->AddText({from.x + Px(metric::kMargin), y}, isMarked ? color::kText : color::kFaint, std::to_string(number).c_str());
    if (*sign) draw->AddText({from.x + Px(metric::kMargin + 18), y}, color::kBlue, sign);
    draw->AddText(nullptr, 0, {from.x + start, y}, color::kText, text.c_str(), nullptr, wrap);
    PushText(nullptr, metric::kSmallText);
    if (!detail.empty()) draw->AddText(nullptr, 0, {from.x + start, y + tall + Px(2)}, color::kMuted, detail.c_str(), nullptr, wrap);
    ImGui::PopFont();
    ImGui::SetCursorPosX(left);
    return pressed;
}

} // namespace

// ─── What it is about ───────────────────────────────────────────────────────

std::string QuestionBox::KeyOf(const Conversation& tab) { return tab.Id() + "/" + tab.Questions().front().request; }

bool QuestionBox::IsTooSoon() const { return !m_asker.empty() && ImGui::GetTime() - m_since <= kDeafFor; }

void QuestionBox::Prepare(const App& app, const Conversation& tab) {
    const Question& question = tab.Questions().front();
    if (m_shown == KeyOf(tab)) return;
    m_shown = KeyOf(tab), m_since = ImGui::GetTime(), m_isOnField = false, m_detailHeight = 0;
    m_previewShown = m_restsOn = -1, m_previewWidth = 0, m_hasMoved = m_isReading = false;
    m_title = m_link = m_folder = m_detail = m_warning = "";
    std::string language;
    m_diff.clear(), m_lines.clear(), m_tokens.clear(), m_choices.clear(), m_page.Clear();
    ToolUse use;
    use.name = question.tool, use.input = question.input, use.state = ToolUse::State::Asking;
    const ToolLook look = LookOf(app, use, question.input);
    const AgentUse words = DescribeUse(app, question.tool, question.input);
    m_warning = words.warning;
    if (ChangesFile(question.tool)) {
        m_diff = ChangeOf(app, use, question.input);
        const bool isNew = question.tool == "Write" && CountOf(m_diff, DiffLine::Kind::Removed) + CountOf(m_diff, DiffLine::Kind::Same) == 0;
        m_title = isNew ? "Create " : "Make this edit to ", m_link = FileOf(question.input), m_folder = look.note;
        if (m_link.empty()) m_title = look.what.empty() ? "Allow an edit that the agent does not show?" : "Make these changes to " + look.what + "?";
    } else if (IsShell(question.tool)) {
        m_title = question.tool == "Bash" ? "Allow this bash command?" : "Allow this PowerShell command?";
        m_detail = TextOf(question.input, "description"), m_lines = LinesOf(TextOf(question.input, "command")), language = question.tool == "Bash" ? "bash" : "powershell";
    } else if (question.tool == "ExitPlanMode") {
        m_title = "Accept this plan?";
        if (!m_asker.empty()) m_lines = LinesOf(TextOf(question.input, "plan")); // it is in the conversation of the agent, which is not here
    } else if (question.tool == "Read") {
        m_title = "Allow reading from ", m_link = FileOf(question.input), m_folder = look.note;
    } else if (IsOwnTool(question.tool)) {
        m_title = words.title + "?", m_lines = words.lines;
        if (question.tool.ends_with("__python")) language = "python", m_lines = LinesOf(TextOf(question.input, "code"));
    } else {
        m_title = "Allow " + (look.name == question.tool || look.what.empty() ? look.name : look.name + ", " + look.what) + "?";
        for (const std::string& line : words.lines) m_lines.push_back(line.starts_with("  ") ? line.substr(2) : line);
    }
    if (!language.empty()) m_tokens = Tokenize(LanguageNamed(language), m_lines);
    if (const size_t newline = m_title.find('\n'); newline != std::string::npos || m_title.size() > 120) {
        std::vector<std::string> titleLines = LinesOf(m_title);
        if (!titleLines.empty()) m_lines.insert(m_lines.begin(), titleLines.begin(), titleLines.end());
        std::string shortTitle = newline != std::string::npos ? m_title.substr(0, newline) : m_title;
        if (shortTitle.size() > 120) {
            size_t cut = 120;
            while (cut > 0 && (static_cast<unsigned char>(shortTitle[cut]) & 0xc0) == 0x80) --cut;
            shortTitle = shortTitle.substr(0, cut) + "...";
        }
        m_title = std::move(shortTitle);
    }
    if (question.tool == "ExitPlanMode" && !tab.own) {
        m_choices = {{Choice::Kind::Yes, "Yes, and edit automatically", ModeRule("acceptEdits")}, {Choice::Kind::Yes, "Yes, and ask before each edit", ModeRule("default")}, {Choice::Kind::No, "No, keep planning", {}}, {Choice::Kind::Tell, "", {}}};
        return;
    }
    m_choices.push_back({Choice::Kind::Yes, "Yes", {}});
    const bool isOwnChange = IsOwnTool(question.tool) && EffectOf(question.tool, question.input) == AgentEffect::Changes;
    const Json rules = !isOwnChange ? question.rules : tab.own ? Json() : ModeRule("acceptEdits"); // an agent gets no other mode by an answer
    if (std::string text = RulesText(app, rules); !text.empty()) m_choices.push_back({Choice::Kind::Yes, std::move(text), rules});
    m_choices.push_back({Choice::Kind::No, "No", {}});
    m_choices.push_back({Choice::Kind::Tell, "", {}});
}

void QuestionBox::DrawAsker(const std::string& name, size_t more, float width) {
    const std::string behind = more == 0 ? "" : std::format("{} more wait{}", more, more == 1 ? "s" : "");
    PushText(nullptr, metric::kTinyText);
    const float room = behind.empty() ? 0 : ImGui::CalcTextSize(behind.c_str()).x + Px(metric::kGap);
    ImGui::PopFont();
    const float left = ImGui::GetCursorPosX(), face = Px(14), line = ReadingLine();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    DrawFace(ImGui::GetWindowDrawList(), {at.x + face / 2, at.y + line / 2}, face, FaceOf(name));
    ImGui::SetCursorPosX(left + face + Px(metric::kGap));
    m_page.Draw({{.text = name, .tint = FaceOf(name).tint, .face = GetFonts().bold}, {.text = " asks", .tint = color::kMuted}}, width - room - face - Px(metric::kGap));
    NameItem(name + " asks");
    if (room > 0) ImGui::GetWindowDrawList()->AddText(GetFonts().body, TextPx(metric::kTinyText), {at.x + width - room + Px(metric::kGap), at.y + Px(2)}, color::kMuted, behind.c_str());
    ImGui::SetCursorPosX(left);
}

void QuestionBox::DrawTitle(App& app, const Conversation& tab, float width) {
    const float left = ImGui::GetCursorPosX(), counter = m_asker.empty() && tab.Questions().size() > 1 ? Px(48) : 0;
    const std::string file = m_link.empty() ? "" : m_link.substr(m_link.find_last_of("/\\") == std::string::npos ? 0 : m_link.find_last_of("/\\") + 1);
    const std::string added = std::format("  +{}", CountOf(m_diff, DiffLine::Kind::Added)), removed = std::format("  -{}", CountOf(m_diff, DiffLine::Kind::Removed));
    std::vector<TextPiece> pieces = {{.text = m_title, .face = GetFonts().bold}};
    if (!file.empty()) pieces.push_back({.text = file, .face = GetFonts().bold, .link = m_link}), pieces.push_back({.text = "?", .face = GetFonts().bold});
    if (!m_folder.empty()) pieces.push_back({.text = "  "}), pieces.push_back({.text = m_folder, .tint = color::kFaint, .size = metric::kSmallText});
    if (CountOf(m_diff, DiffLine::Kind::Added)) pieces.push_back({.text = added, .tint = color::kGreen, .size = metric::kSmallText});
    if (CountOf(m_diff, DiffLine::Kind::Removed)) pieces.push_back({.text = removed, .tint = color::kRed, .size = metric::kSmallText});
    if (const ChatEntry* agent = tab.Lines().AgentOf(tab.Questions().front().id)) DrawAsker(AgentNameOf(agent->tool), 0, width - counter); // with many at work, the command alone does not say whose it is
    const ImVec2 from = ImGui::GetCursorScreenPos();
    OpenLink(app, m_page.Draw(pieces, width - counter));
    if (counter > 0) {
        const std::string text = std::format("1 of {}", tab.Questions().size());
        ImGui::GetWindowDrawList()->AddText(GetFonts().body, TextPx(metric::kTinyText), {from.x + width - Px(36), from.y + Px(2)}, color::kFaint, text.c_str());
    }
    ImGui::SetCursorPosX(left);
    if (!m_detail.empty()) m_page.Draw({{.text = m_detail, .tint = color::kMuted}}, width);
    ImGui::SetCursorPosX(left);
    const std::string warning = m_warning.empty() ? "" : Labeled(icon::kTriangleAlert, m_warning);
    if (!m_warning.empty()) m_page.Draw({{.text = warning, .tint = color::kGold}}, width), NameItem(m_warning);
    ImGui::SetCursorPosX(left);
}

void QuestionBox::DrawDetail(float width) {
    if (m_diff.empty() && m_lines.empty()) return;
    const float screenLimit = std::max(Px(80), ImGui::GetMainViewport()->Size.y * 0.30f);
    const float left = ImGui::GetCursorPosX(), most = std::min(Px(kMostDetail), screenLimit);
    const float height = m_detailHeight > 0 ? std::min(m_detailHeight, most) : most;
    ImGui::BeginChild("##detail", {width, height}, 0, m_detailHeight > most ? 0 : ImGuiWindowFlags_NoScrollWithMouse);
    const float top = ImGui::GetCursorPosY(), inner = ImGui::GetContentRegionAvail().x;
    if (!m_diff.empty()) {
        DrawDiff(m_page, "##diff", m_diff, LanguageOf(m_link), 0, inner);
    } else {
        DrawCode(m_page, "##code", {.lines = &m_lines, .tokens = m_tokens.empty() ? nullptr : &m_tokens}, inner);
    }
    m_detailHeight = ImGui::GetCursorPosY() - top;
    ImGui::EndChild();
    ImGui::SetCursorPosX(left);
}

// ─── The answers ────────────────────────────────────────────────────────────

bool QuestionBox::DrawTell(Question& question, int number, float width) {
    const float left = ImGui::GetCursorPosX(), row = Px(metric::kField), column = Px(metric::kMargin + 18);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const bool isMarked = question.marked == number - 1;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (isMarked) draw->AddRectFilled(from, {from.x + width, from.y + row}, color::kSelection, Px(metric::kSmallCorner));
    draw->AddText({from.x + Px(metric::kMargin), from.y + ImFloor((row - ImGui::GetFontSize()) / 2)}, isMarked ? color::kText : color::kFaint, std::to_string(number).c_str());
    ImGui::SetCursorPosX(left + column - ImGui::GetStyle().FramePadding.x);
    ImGui::SetNextItemWidth(width - column);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS); // the row shows that it has the keyboard
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, ImFloor((row - ImGui::GetFontSize()) / 2)));
    if (isMarked && !m_isOnField && !m_isReading && m_asker.empty()) ImGui::SetKeyboardFocusHere();
    const bool sends = ImGui::InputTextWithHint("##tell", question.tool == "AskUserQuestion" ? "Other..." : "Tell the agent what to do instead", &question.message, ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemActivated()) question.marked = number - 1;
    m_isOnField = ImGui::IsItemActive();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::SetCursorPosX(left);
    return sends && !question.message.empty();
}

int QuestionBox::DrawChoices(Question& question, float width) {
    const int count = static_cast<int>(m_choices.size());
    int pressed = -1;
    if (m_hasKeys && ImGui::GetTime() - m_since > kDeafFor) {
        if (TakeKey(ImGuiKey_UpArrow)) question.marked = (question.marked + count - 1) % count;
        if (TakeKey(ImGuiKey_DownArrow)) question.marked = (question.marked + 1) % count;
        const bool isTelling = m_choices[static_cast<size_t>(question.marked)].kind == Choice::Kind::Tell;
        if (!isTelling && m_isOnField) ImGui::ClearActiveID(), m_isOnField = false;
        if (!isTelling) {
            if (TakeKey(ImGuiKey_Enter)) pressed = question.marked;
            if (const int number = PressedNumber(); number >= 0 && number < count) {
                question.marked = number;
                if (m_choices[static_cast<size_t>(number)].kind != Choice::Kind::Tell) pressed = number;
            }
        }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, Px(2)));
    for (int i = 0; i < count; ++i) {
        const Choice& choice = m_choices[static_cast<size_t>(i)];
        if (choice.kind == Choice::Kind::Tell ? DrawTell(question, i + 1, width) : Row(i + 1, choice.text, "", question.marked == i && m_asker.empty(), "", width)) pressed = i;
    }
    ImGui::PopStyleVar();
    return pressed;
}

void QuestionBox::DrawPermission(App& app, Conversation& tab, float width) {
    Question& question = tab.Questions().front();
    DrawTitle(app, tab, width);
    ImGui::Dummy({0, Px(metric::kGap)});
    DrawDetail(width);
    ImGui::Dummy({0, Px(metric::kGap)});
    const int pressed = DrawChoices(question, width);
    if (pressed < 0 || IsTooSoon()) return;
    const Choice& choice = m_choices[static_cast<size_t>(pressed)];
    if (choice.kind == Choice::Kind::Yes) tab.Allow(0, choice.rules, nullptr);
    else tab.Refuse(0, choice.kind == Choice::Kind::Tell ? question.message : "");
}

// ─── A question with options ────────────────────────────────────────────────

bool QuestionBox::IsAnswered(const Question& question, size_t part) { return std::ranges::contains(question.chosen[part], true) || !question.others[part].empty(); }

Json QuestionBox::AnswerOf(const Question& question, const Json& parts) {
    Json answers = Json::object();
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string text;
        const Json& options = PartOf(parts[i], "options");
        // Its preview does not go back with it: Claude wrote it in the question, and would pay for the same text again.
        for (size_t option = 0; option < options.size(); ++option)
            if (question.chosen[i][option]) text += (text.empty() ? "" : ", ") + TextOf(options[option], "label");
        if (!question.others[i].empty()) text += (text.empty() ? "" : ", ") + question.others[i];
        answers[TextOf(parts[i], "question")] = text;
    }
    Json input = question.input;
    input["answers"] = std::move(answers);
    return input;
}

void QuestionBox::DrawParts(Question& question, const Json& parts) {
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) ImGui::SameLine(0, Px(metric::kGap));
        const bool isNow = i == question.part;
        const std::string title = TextOf(parts[i], "header").empty() ? std::to_string(i + 1) : TextOf(parts[i], "header");
        ImGui::PushStyleColor(ImGuiCol_Button, isNow ? color::kSelection : IM_COL32_BLACK_TRANS);
        ImGui::PushStyleColor(ImGuiCol_Text, isNow ? color::kText : color::kMuted);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Button((IsAnswered(question, i) ? Labeled(icon::kCheck, title) : title).c_str())) question.part = i, question.marked = 0;
        ImGui::PopID();
        ImGui::PopStyleColor(2);
    }
}

bool QuestionBox::DrawOptions(Question& question, const Json& part, float width) {
    const Json& options = PartOf(part, "options");
    std::vector<bool>& chosen = question.chosen[question.part];
    std::string& other = question.others[question.part];
    const bool isMulti = FlagOf(part, "multiSelect");
    const int count = static_cast<int>(options.size()), rows = count + 1;
    const bool hasPreview = PreviewOf(question, part) >= 0;
    int pressed = -1, restsOn = -1;
    bool isAnswered = false;
    if (m_hasKeys && ImGui::GetTime() - m_since > kDeafFor) {
        if (TakeKey(ImGuiKey_UpArrow)) question.marked = (question.marked + rows - 1) % rows, m_isReading = false;
        if (TakeKey(ImGuiKey_DownArrow)) question.marked = (question.marked + 1) % rows, m_isReading = false;
        const bool isTelling = question.marked == count;
        if (!isTelling && m_isOnField) ImGui::ClearActiveID(), m_isOnField = false;
        if (!isTelling) {
            if (isMulti && TakeKey(ImGuiKey_Space)) pressed = question.marked;
            if (TakeKey(ImGuiKey_Enter)) isMulti && std::ranges::contains(chosen, true) ? void(isAnswered = true) : void(pressed = question.marked);
            if (const int number = PressedNumber(); number >= 0 && number < rows) question.marked = number, pressed = number < count ? number : -1;
        }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, Px(2)));
    for (int i = 0; i < count; ++i) {
        const Json& option = options[static_cast<size_t>(i)];
        const bool isChosen = chosen[static_cast<size_t>(i)];
        const char* sign = isMulti ? (isChosen ? icon::kCheck : icon::kSquare) : isChosen ? icon::kCircleDot : icon::kCircle;
        if (Row(i + 1, TextOf(option, "label"), TextOf(option, "description"), question.marked == i, sign, width)) pressed = question.marked = i;
        if (hasPreview && m_hasMoved && ImGui::IsItemHovered(ImGuiHoveredFlags_Stationary)) restsOn = i;
    }
    // The mouse moves the mark as the arrows do, so that Enter answers with what the preview shows. Not away from a text that is written.
    if (restsOn >= 0 && restsOn != m_restsOn && question.marked != count) question.marked = restsOn;
    m_restsOn = restsOn;
    m_hasMoved |= ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0;
    std::swap(question.message, other); // the field writes the answer of this part
    const bool sends = DrawTell(question, rows, width);
    std::swap(question.message, other);
    ImGui::PopStyleVar();
    if (!isMulti && question.marked == count && !other.empty()) std::ranges::fill(chosen, false);
    if (sends) return true;
    if (pressed < 0) return isAnswered;
    const size_t index = static_cast<size_t>(pressed);
    if (isMulti) return chosen[index] = !chosen[index], false;
    std::ranges::fill(chosen, false);
    chosen[index] = true;
    other.clear();
    return true;
}

int QuestionBox::PreviewOf(const Question& question, const Json& part) const {
    const Json& options = PartOf(part, "options");
    const int count = static_cast<int>(options.size());
    const auto has = [&](int option) { return option >= 0 && option < count && !TextOf(options[static_cast<size_t>(option)], "preview").empty(); };
    if (const int pointed = question.marked == count ? m_restsOn : question.marked; has(pointed)) return pointed;
    for (int i = 0; i < count; ++i)
        if (question.chosen[question.part][static_cast<size_t>(i)] && has(i)) return i;
    for (int i = 0; i < count; ++i)
        if (has(i)) return i;
    return -1;
}

void QuestionBox::DrawPreview(const Question& question, const Json& part, float width, float least, float most) {
    const Json& options = PartOf(part, "options");
    const int shown = PreviewOf(question, part);
    const Json& option = options[static_cast<size_t>(shown)];
    const std::string label = TextOf(option, "label"), caption = "Text of \"" + label + "\"";
    std::string text = TextOf(option, "preview");
    std::erase(text, '\r');
    const float top = ImGui::GetCursorPosY(), pad = Px(kPadding), row = ReadingLine();
    const float room = width - 2 * pad - ImGui::GetStyle().ScrollbarSize; // the bar has its place also when it is not needed, so that no line moves
    const bool isOther = shown != m_previewShown || question.part != m_previewPart;
    if (isOther) m_page.Clear(), ImGui::SetNextWindowScroll({0, 0});
    if (question.part != m_previewPart || width != m_previewWidth) {
        // All have the height of the longest: the options would move under the mouse if it changed with each one.
        m_previewHeight = 0;
        const float size = TextPx(metric::kText);
        for (const Json& each : options) m_previewHeight = std::max(m_previewHeight, std::round(GetFonts().mono->CalcTextSizeA(size, FLT_MAX, room, TextOf(each, "preview").c_str()).y / size) * row + 2 * pad);
    }
    m_previewShown = shown, m_previewPart = question.part, m_previewWidth = width;
    PushText(nullptr, metric::kSmallText);
    ClippedText(caption.c_str(), width, color::kMuted);
    ImGui::PopFont();
    const float height = std::max(std::min(m_previewHeight, most), least - (ImGui::GetCursorPosY() - top));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kPreviewBox);
    ImGui::PushStyleColor(ImGuiCol_Border, color::kLine);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kSmallCorner));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::BeginChild("##preview", {width, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    m_page.Draw({{.text = text, .face = GetFonts().mono}}, room);
    m_previewHeight = std::max(m_previewHeight, ImGui::GetItemRectSize().y + 2 * pad);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_isReading = ImGui::IsWindowHovered();
    const ImVec2 at = ImGui::GetWindowPos();
    m_previewState = std::format("{{\"of\":{},\"text\":{},\"box\":[{:.0f},{:.0f},{:.0f},{:.0f}],\"scroll\":[{:.0f},{:.0f}],\"copied\":{}}}", Quoted(label), Quoted(text), at.x, at.y, width, height, ImGui::GetScrollY(), ImGui::GetScrollMaxY(), Quoted(m_page.Copied()));
    ImGui::EndChild();
}

void QuestionBox::DrawAsked(Conversation& tab, float width) {
    Question& question = tab.Questions().front();
    const Json parts = PartOf(question.input, "questions");
    if (question.chosen.size() != parts.size()) {
        question.chosen.clear();
        for (const Json& part : parts) question.chosen.emplace_back(PartOf(part, "options").size(), false);
        question.others.assign(parts.size(), "");
    }
    if (parts.empty()) return tab.Refuse(0, "The question came without its text. Ask it again.");
    const bool isOne = parts.size() == 1;
    if (!isOne) DrawParts(question, parts), ImGui::Dummy({0, Px(metric::kGap)});
    const float left = ImGui::GetCursorPosX();
    const Json& part = parts[question.part];
    const std::string text = TextOf(part, "question");
    m_page.Draw({{.text = text, .face = GetFonts().bold}}, width);
    ImGui::SetCursorPosX(left);
    if (FlagOf(part, "multiSelect")) m_page.Draw({{.text = "Choose as many as you want", .tint = color::kFaint, .size = metric::kSmallText}}, width);
    ImGui::Dummy({0, Px(metric::kGap)});
    ImGui::PushID(static_cast<int>(question.part));
    const bool hasPreview = PreviewOf(question, part) >= 0, isBeside = hasPreview && width >= Px(kBesideFrom);
    const float column = isBeside ? ImFloor(width * kOptionsPart) : width, panel = ImGui::GetCurrentWindow()->ParentWindow->Size.y, above = ImGui::GetCursorPosY();
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const bool isDone = DrawOptions(question, part, column);
    if (hasPreview) {
        const float tall = ImGui::GetCursorPosY() - above, free = isBeside ? panel : panel - ImGui::GetCursorPosY() - Px(kUnderPreview);
        const float most = std::max(Px(kLeastPreview), std::min({Px(kMostPreview), panel * 0.45f, free}));
        if (isBeside) ImGui::SetCursorScreenPos({corner.x + column + Px(metric::kMargin), corner.y});
        else ImGui::Dummy({0, Px(metric::kGap)}), ImGui::SetCursorPosX(left);
        ImGui::BeginGroup();
        DrawPreview(question, part, isBeside ? width - column - Px(metric::kMargin) : width, isBeside ? tall : 0, most);
        ImGui::EndGroup();
    }
    ImGui::PopID();
    const auto open = [&] {
        for (size_t i = 0; i < parts.size(); ++i)
            if (!IsAnswered(question, i)) return i;
        return parts.size();
    }();
    bool sends = isDone && open == parts.size() && (isOne || question.part + 1 == parts.size());
    if (isDone && !sends) question.part = open < parts.size() ? open : parts.size() - 1, question.marked = 0, m_since = ImGui::GetTime() - kDeafFor, m_isOnField = m_hasMoved = false;
    if (!isOne || FlagOf(part, "multiSelect")) {
        ImGui::Dummy({0, Px(metric::kGap)});
        ImGui::BeginDisabled(open < parts.size());
        sends |= TextButton(icon::kCheck, isOne ? "Send the answer" : "Send the answers", true);
        ImGui::EndDisabled();
    }
    if (sends && !IsTooSoon()) tab.Allow(0, nullptr, AnswerOf(question, parts));
}

void QuestionBox::Draw(App& app, Conversation& tab, float width, bool hasKeys, std::optional<size_t> more) {
    m_hasKeys = hasKeys && !more && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    m_asker = more && tab.own ? tab.own->name : "", m_more = more.value_or(0);
    m_previewState.clear();
    if (tab.Questions().empty()) return void(m_shown.clear());
    const bool isAsked = tab.Questions().front().tool == "AskUserQuestion";
    Prepare(app, tab);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float left = ImGui::GetCursorPosX(), padding = Px(kPadding);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2); // the box is behind, and its height is known only at the end
    draw->ChannelsSetCurrent(1);
    m_page.Begin();
    ImGui::SetCursorPos({left + padding, ImGui::GetCursorPosY() + padding});
    ImGui::BeginGroup();
    ImGui::PushID(m_shown.c_str()); // what is written for one question does not go into the next
    if (!m_asker.empty()) DrawAsker(m_asker, m_more, width - 2 * padding);
    if (isAsked) DrawAsked(tab, width - 2 * padding);
    else DrawPermission(app, tab, width - 2 * padding);
    if (m_asker.empty()) {
        PushText(nullptr, metric::kTinyText);
        Tinted("Esc to cancel", color::kFaint);
        ImGui::PopFont();
    } else if (TextButton(icon::kMessageSquare, "Open its conversation")) {
        app.chat.Show(app.chat.IndexOf(tab));
    }
    ImGui::PopID();
    ImGui::EndGroup();
    m_page.End();
    const ImVec2 to{from.x + width, ImGui::GetItemRectMax().y + padding};
    draw->ChannelsSetCurrent(0);
    draw->AddRectFilled(from, to, kBox, Px(metric::kLargeCorner));
    draw->AddRect(from, to, kEdge, Px(metric::kLargeCorner));
    draw->ChannelsMerge();
    ImGui::SetCursorScreenPos({from.x, to.y});
    ImGui::Dummy({0, 0});
    if (tab.Questions().empty() || KeyOf(tab) != m_shown) return;
    if (m_hasKeys && TakeKey(ImGuiKey_Escape)) tab.Refuse(0, "");
}

std::string QuestionBox::State() const {
    std::string text, change;
    if (!m_shown.empty())
        for (const DiffLine& line : std::span(m_diff).first(std::min(m_diff.size(), kMostTold)))
            change += (change.empty() ? "" : ",") + Quoted((line.kind == DiffLine::Kind::Added ? "+" : line.kind == DiffLine::Kind::Removed ? "-" : line.kind == DiffLine::Kind::Same ? " " : "") + line.text);
    if (!m_shown.empty())
        for (const Choice& choice : m_choices) text += (text.empty() ? "" : ",") + Quoted(choice.kind == Choice::Kind::Tell ? "..." : choice.text);
    return "\"agentAsker\":" + Quoted(m_shown.empty() ? "" : m_asker) + ",\"agentMore\":" + std::to_string(m_shown.empty() ? 0 : m_more) + ",\"agentHears\":" + std::string(!m_shown.empty() && ImGui::GetTime() - m_since > kDeafFor ? "true" : "false") + ",\"agentChoices\":[" + text + "],\"agentQuestion\":" + Quoted(m_shown.empty() ? "" : m_title) + ",\"agentFile\":" + Quoted(m_shown.empty() ? "" : m_link) + ",\"agentChange\":[" + change + "],\"agentPreview\":" + (m_previewState.empty() ? "null" : m_previewState);
}

} // namespace next
