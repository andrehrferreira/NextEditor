#include "agent/draw_entries.h"
#include "agent/accounts.h"
#include "agent/agent_words.h"
#include "agent/claude_link.h"
#include "agent/draw_markdown.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "platform/files.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <optional>
#include <ranges>

namespace next {
namespace {

using Kind = ChatEntry::Kind;
using State = ToolUse::State;

// Places of the extension: the dots in a column of 30 at the left, each step with 8 above and below.
constexpr float kGutter = 30;
constexpr float kDotCenter = 12.5f;
constexpr float kDotRadius = 3.5f;
constexpr float kStepPadding = 8;
constexpr float kBoxPadding = 8;
constexpr float kBeforeMeasured = 48;
constexpr size_t kMeasuredPerFrame = 12;
/// The rows of the work are short, and a column must be full in one frame.
constexpr size_t kMeasuredInWork = 60;
/// Lines that a card shows before the person opens it.
constexpr size_t kShownChange = 14;
constexpr size_t kShownOutput = 6;
constexpr size_t kShownCommand = 3;
constexpr size_t kShownPerson = 8;
constexpr size_t kShownSteps = 3;
/// Of a text in the feed of the work, before the person opens it.
constexpr size_t kShownText = 5;
constexpr size_t kShownLetters = 420;
constexpr float kThumbnail = 420;
/// Height of the pictures of a step in the work.
constexpr float kWorkPicture = 56;
constexpr float kChipPicture = 48;
constexpr float kChipClose = 18;
constexpr float kLongestChip = 200;
constexpr ImU32 kPersonBox = IM_COL32(37, 38, 39, 255);
/// A message of the person as the title of its turn in the work.
constexpr float kTurn = 30;
/// Pictures of the tools that an answer in the chat shows, the last ones.
constexpr size_t kChatPictures = 3;

bool IsStep(const ChatEntry& entry) { return entry.kind != Kind::Person; }
/// What goes to the chat: what the person and Claude say, and the plan, which is an answer to approve.
bool IsSaid(const ChatEntry& entry) { return entry.kind != Kind::Thinking && entry.kind != Kind::Relayed && (entry.kind != Kind::Tool || entry.tool.name == "ExitPlanMode"); }

/// One line that tells what a relayed message is about: the summary of a task, or its first line that is not a wrapper.
std::string HeadlineOf(const std::string& text) {
    constexpr size_t kLongest = 140;
    constexpr std::string_view kWrappers[] = {"<", "[", "Another Claude session", "That \"other Claude session\"", "The text below", "Notes above"};
    std::string line = text.substr(text.find("<summary>") == std::string::npos ? 0 : text.find("<summary>") + 9);
    for (size_t at = 0; at < line.size();) {
        const size_t end = std::min(line.find('\n', at), line.size());
        const size_t from = std::min(line.find_first_not_of(" \t", at), end);
        const std::string_view each = std::string_view(line).substr(from, end - from);
        if (!each.empty() && (text.contains("<summary>") || std::ranges::none_of(kWrappers, [&](std::string_view start) { return each.starts_with(start); })))
            return std::string(each.substr(0, std::min(each.find("</summary>"), kLongest)));
        at = end + 1;
    }
    return "message";
}
bool IsShell(const ToolUse& tool) { return tool.name == "Bash" || tool.name == "PowerShell"; }
bool IsOwnPython(const ToolUse& tool) { return IsOwnTool(tool.name) && tool.name.ends_with("__python"); }
/// If an agent did something besides getting its order.
bool HasSteps(const ToolUse& tool) { return std::ranges::any_of(tool.steps, [](const ChatEntry& step) { return step.kind != Kind::Person; }); }
bool OnlyLooks(const ToolUse& tool) { return tool.name == "Read" || tool.name == "Grep" || tool.name == "Glob"; }

/// What the feed of the work shows: texts, pictures, edits and reads, what failed or waits for the person, and the agents. The rest is in the conversation.
bool IsFed(const ChatEntry& entry) {
    constexpr std::string_view kFiles[] = {"Read", "Edit", "MultiEdit", "Write", "NotebookEdit"};
    if (entry.kind != Kind::Tool) return entry.kind != Kind::Thinking;
    const ToolUse& tool = entry.tool;
    return tool.state == State::Failed || tool.state == State::Asking || !tool.pictures.empty() || IsOfAgent(tool) || std::ranges::find(kFiles, tool.name) != std::end(kFiles);
}
/// A read that went well, or goes on: several of them one after another are one line.
bool IsPlainRead(const ChatEntry& entry) { return entry.kind == Kind::Tool && entry.tool.name == "Read" && entry.tool.pictures.empty() && entry.tool.state != State::Failed && entry.tool.state != State::Asking; }

/// Changes when the line of several reads has to be measured again.
size_t GroupOf(const EntryRow& row) {
    if (row.reads.empty()) return 0;
    size_t sum = row.reads.size();
    for (const ChatEntry* read : row.reads) sum = sum * 31 + static_cast<size_t>(read->revision);
    return sum * 2 + (row.entry->drawn.showsReads ? 1 : 0);
}

/// The first lines of a text, for the feed of the work, and how many lines are left out.
std::pair<std::string, size_t> StartOf(const std::string& text) {
    size_t end = 0, lines = 0;
    for (size_t at = 0; at < text.size() && lines < kShownText && at < kShownLetters; at = end + 1) {
        end = std::min(text.find('\n', at), text.size());
        if (text.find_first_not_of(" \t\r", at) < end) ++lines;
    }
    if (end > kShownLetters + kShownLetters / 4) { // one long paragraph: at the end of a word
        end = text.find_last_of(" \n", kShownLetters);
        if (end == std::string::npos || end == 0) for (end = kShownLetters; (static_cast<uint8_t>(text[end]) & 0xC0) == 0x80;) --end;
    }
    if (text.find_first_not_of(" \t\r\n", end) == std::string::npos) return {text, 0};
    return {text.substr(0, end) + (text[end] == '\n' ? "" : "\u2026"), 1 + static_cast<size_t>(std::ranges::count(text.substr(text.find_first_not_of(" \t\r\n", end)), '\n'))};
}

ImU32 DotTint(const ChatEntry& entry) {
    if (entry.kind == Kind::Problem) return color::kRed;
    if (entry.kind != Kind::Tool) return entry.isLive ? color::kBlue : color::kFaint;
    switch (entry.tool.state) {
    case State::Done: return color::kGreen;
    case State::Failed: return color::kRed;
    case State::Refused: return color::kFaint;
    default: return color::kBlue;
    }
}

/// Blocks of an answer, read again only when the text changes.
const std::vector<MarkBlock>& BlocksOf(ChatEntry& entry, const std::string& text) {
    if (entry.drawn.blocks.empty() && !text.empty()) entry.drawn.blocks = ReadMarkdown(text);
    return entry.drawn.blocks;
}

std::string Joined(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) text += line + "\n";
    return text;
}

/// What a tool was asked to run, for the part IN of its card.
std::string AskedText(const App& app, const ToolUse& tool, const Json& input) {
    for (const char* name : {"command", "code"})
        if (std::string text = TextOf(input, name); !text.empty()) return text;
    if (IsOwnTool(tool.name)) return Joined(DescribeUse(app, tool.name, input).lines);
    if (std::string prompt = TextOf(input, "prompt"); !prompt.empty()) return prompt;
    return input.empty() ? "" : input.dump(2, ' ', false, Json::error_handler_t::replace);
}

ImTextureID TextureOf(const LiveTexture& picture) { return reinterpret_cast<ImTextureID>(picture.View()); }

/// Of the faces of the agents: the colours of the logo and others far enough from them and from each other to tell apart,
/// all clear on the dark panel.
constexpr ImU32 kFaceTints[] = {brand::kCyan,
                                brand::kBlue,
                                brand::kViolet,
                                IM_COL32(16, 185, 160, 255),
                                IM_COL32(214, 51, 196, 255),
                                IM_COL32(240, 80, 110, 255),
                                IM_COL32(240, 170, 40, 255),
                                IM_COL32(70, 200, 90, 255),
                                IM_COL32(250, 120, 40, 255),
                                IM_COL32(175, 215, 45, 255),
                                IM_COL32(180, 145, 255, 255),
                                IM_COL32(120, 200, 255, 255)};
constexpr int kHeads = 4, kEyes = 5, kMouths = 5, kExtras = 3;
constexpr ImU32 kFaceInk = IM_COL32(22, 22, 26, 255);
constexpr float kFace = 14;

void AddRows(std::vector<EntryRow>& rows, std::vector<ChatEntry>& steps, size_t index, const ChatEntry& agent) {
    for (ChatEntry& step : steps) {
        if (step.kind == Kind::Person) continue; // what it was told
        rows.push_back({&step, index, &agent});
        if (step.kind == Kind::Tool && IsOfAgent(step.tool)) AddRows(rows, step.tool.steps, index, step);
    }
}

void AddNames(std::vector<std::string>& names, const std::vector<ChatEntry>& entries) {
    for (const ChatEntry& entry : entries) {
        if (entry.kind != Kind::Tool || !IsOfAgent(entry.tool) || !HasSteps(entry.tool)) continue;
        if (std::string name = AgentNameOf(entry.tool); std::ranges::find(names, name) == names.end()) names.push_back(std::move(name));
        AddNames(names, entry.tool.steps);
    }
}

} // namespace

std::vector<std::string> PicturesNamed(const App& app, const std::string& text) {
    constexpr std::string_view kApart = " \t\r\n()[]<>`\"'|*";
    std::vector<std::string> files;
    const auto add = [&](std::string name) {
        if (name.starts_with("file:///")) name.erase(0, 8);
        for (const std::string& each : {name, Decoded(name)}) {
            if (each.empty() || !IsUtf8(each) || !CanSeeFile(PathFrom(each))) continue;
            std::error_code problem;
            const std::filesystem::path file = app.chat.Folder() / PathFrom(each);
            if (!std::filesystem::is_regular_file(file, problem)) continue;
            if (const std::string whole = PathText(file); std::ranges::find(files, whole) == files.end()) files.push_back(whole);
            return true;
        }
        return false;
    };
    for (size_t at = text.find_first_not_of(kApart); at < text.size(); at = text.find_first_not_of(kApart, at)) {
        // A path between marks can have spaces.
        const char mark = at ? text[at - 1] : ' ';
        const char* const closing = mark == '(' ? ")\n" : mark == '<' ? ">\n" : mark == '`' ? "`\n" : mark == '"' ? "\"\n" : nullptr;
        if (const size_t close = closing ? text.find_first_of(closing, at) : std::string::npos; close != std::string::npos && add(text.substr(at, close - at))) {
            at = close;
            continue;
        }
        const size_t end = std::min(text.find_first_of(kApart, at), text.size());
        std::string word = text.substr(at, end - at);
        at = end;
        while (!word.empty() && std::string_view(".,:;!?").find(word.back()) != std::string_view::npos) word.pop_back();
        add(std::move(word));
    }
    return files;
}

std::string AgentFace::Code() const { return std::format("c{}h{}e{}m{}x{}", std::ranges::find(kFaceTints, tint) - std::begin(kFaceTints), head, eyes, mouth, extra); }

AgentFace FaceOf(std::string_view name) {
    uint32_t hash = 2166136261u; // FNV-1a, then mixed so that names that differ by one letter differ in every part
    for (const char letter : name) hash = (hash ^ static_cast<uint8_t>(letter)) * 16777619u;
    hash ^= hash >> 16, hash *= 0x7feb352du, hash ^= hash >> 15, hash *= 0x846ca68bu, hash ^= hash >> 16;
    AgentFace face;
    const auto take = [&](int count) {
        const int part = static_cast<int>(hash % static_cast<uint32_t>(count));
        hash /= static_cast<uint32_t>(count);
        return part;
    };
    face.tint = kFaceTints[take(static_cast<int>(std::size(kFaceTints)))];
    face.head = take(kHeads), face.eyes = take(kEyes), face.mouth = take(kMouths), face.extra = take(kExtras);
    return face;
}

AgentFace MainFace() { return {IM_COL32(205, 207, 212, 255), 0, 0, 0, 0}; }

void DrawFace(ImDrawList* draw, ImVec2 center, float size, const AgentFace& face, float alpha) {
    const auto tinted = [&](ImU32 tint) { return ImGui::GetColorU32(tint, alpha); };
    const float r = size / 2 * (face.extra == 1 ? 0.84f : 1), line = std::max(1.0f, size / 11);
    const ImVec2 c{center.x, center.y + (face.extra == 1 ? size / 2 - r : 0)};
    const ImU32 skin = tinted(face.tint), ink = tinted(kFaceInk);
    if (face.extra == 1) { // an antenna over the head
        draw->AddLine({c.x, c.y - r}, {c.x + r * 0.3f, center.y - size / 2 + line}, skin, line);
        draw->AddCircleFilled({c.x + r * 0.3f, center.y - size / 2 + line}, line * 1.2f, skin);
    }
    switch (face.head) {
    case 0: draw->AddCircleFilled(c, r, skin); break;
    case 1: draw->AddRectFilled({c.x - r, c.y - r}, {c.x + r, c.y + r}, skin, r * 0.45f); break;
    case 2: draw->AddNgonFilled(c, r * 1.08f, skin, 6); break;
    default: // ears
        draw->AddTriangleFilled({c.x - r * 0.95f, c.y - r * 0.15f}, {c.x - r * 0.8f, c.y - r * 1.05f}, {c.x - r * 0.15f, c.y - r * 0.8f}, skin);
        draw->AddTriangleFilled({c.x + r * 0.95f, c.y - r * 0.15f}, {c.x + r * 0.8f, c.y - r * 1.05f}, {c.x + r * 0.15f, c.y - r * 0.8f}, skin);
        draw->AddCircleFilled({c.x, c.y + r * 0.08f}, r * 0.92f, skin);
        break;
    }
    const float eyeX = r * 0.38f, eyeY = c.y - r * 0.12f;
    for (const float side : {-1.0f, 1.0f}) {
        const ImVec2 eye{c.x + side * eyeX, eyeY};
        switch (face.eyes) {
        case 0: draw->AddCircleFilled(eye, r * 0.14f, ink); break;
        case 1:
            draw->AddCircleFilled(eye, r * 0.22f, tinted(IM_COL32_WHITE));
            draw->AddCircleFilled({eye.x + side * r * 0.04f, eye.y + r * 0.03f}, r * 0.12f, ink);
            break;
        case 2: draw->AddLine({eye.x - r * 0.16f, eye.y}, {eye.x + r * 0.16f, eye.y}, ink, line); break;
        case 3: // happy, as ^ ^
            draw->AddLine({eye.x - r * 0.17f, eye.y + r * 0.08f}, {eye.x, eye.y - r * 0.1f}, ink, line);
            draw->AddLine({eye.x, eye.y - r * 0.1f}, {eye.x + r * 0.17f, eye.y + r * 0.08f}, ink, line);
            break;
        default: break; // one eye in the middle, below
        }
    }
    if (face.eyes == 4) {
        draw->AddCircleFilled({c.x, eyeY}, r * 0.3f, tinted(IM_COL32_WHITE));
        draw->AddCircleFilled({c.x, eyeY + r * 0.04f}, r * 0.15f, ink);
    }
    const float mouthY = c.y + r * 0.38f;
    switch (face.mouth) {
    case 0: draw->PathArcTo({c.x, mouthY - r * 0.2f}, r * 0.3f, 0.2f * IM_PI, 0.8f * IM_PI), draw->PathStroke(ink, 0, line); break;
    case 1: draw->AddLine({c.x - r * 0.25f, mouthY}, {c.x + r * 0.25f, mouthY}, ink, line); break;
    case 2: draw->AddCircleFilled({c.x, mouthY}, r * 0.13f, ink); break;
    case 3: draw->PathArcTo({c.x, mouthY - r * 0.08f}, r * 0.3f, 0, IM_PI), draw->PathFillConvex(ink); break;
    default: draw->AddLine({c.x - r * 0.25f, mouthY + r * 0.06f}, {c.x + r * 0.22f, mouthY - r * 0.08f}, ink, line); break; // sideways
    }
    if (face.extra == 2)
        for (const float side : {-1.0f, 1.0f}) draw->AddCircleFilled({c.x + side * r * 0.62f, c.y + r * 0.25f}, r * 0.13f, tinted(IM_COL32(255, 255, 255, 110)));
}

std::vector<std::string> AgentsIn(const std::vector<ChatEntry>& entries) {
    std::vector<std::string> names;
    AddNames(names, entries);
    return names;
}

void EntryView::Link(std::string link) {
    if (!link.empty()) m_action = {EntryAction::Kind::OpenLink, std::move(link), 0};
}

void EntryView::Prepare(ChatEntry& entry) const {
    ChatEntry::Drawn& drawn = entry.drawn;
    if (drawn.revision == entry.revision) return;
    drawn.revision = entry.revision;
    drawn.blocks.clear(), drawn.start.clear();
    if (entry.kind == Kind::Text) drawn.pictures = PicturesNamed(m_app, entry.text);
    if (entry.kind != Kind::Tool) return;
    drawn.input = InputOf(entry.tool);
    drawn.look = LookOf(m_app, entry.tool, drawn.input);
    drawn.diff = ChangeOf(m_app, entry.tool, drawn.input);
    drawn.output = entry.tool.output.empty() ? std::vector<std::string>() : LinesOf(entry.tool.output);
    const std::string asked = AskedText(m_app, entry.tool, drawn.input);
    drawn.code = asked.empty() ? std::vector<std::string>() : LinesOf(asked);
}

// ─── Cards ──────────────────────────────────────────────────────────────────

void EntryView::DrawMore(ChatEntry& entry, size_t hidden) {
    const bool isAll = entry.fold == ChatEntry::Fold::Open;
    if (!hidden && !isAll) return;
    ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    PushText(nullptr, metric::kSmallText);
    const std::string label = isAll ? Labeled(icon::kChevronUp, "Show less") : Labeled(icon::kChevronDown, std::format("{} more line{}", hidden, hidden == 1 ? "" : "s"));
    if (ImGui::Button((label + "###more").c_str())) entry.fold = !isAll ? ChatEntry::Fold::Open : show == EntryShow::Work ? ChatEntry::Fold::Part : ChatEntry::Fold::Own;
    ImGui::PopFont();
    ImGui::PopStyleColor(2);
}

/// At its own size, or smaller when it is wider than the room.
ImVec2 SizeIn(const LiveTexture& picture, float width) {
    const float wide = static_cast<float>(picture.Width()), shown = std::min(width, wide);
    return {shown, shown * static_cast<float>(picture.Height()) / wide};
}

void EntryView::DrawPicture(const LiveTexture& picture, ImVec2 size, const std::string& name) {
    const float wide = static_cast<float>(picture.Width()), high = static_cast<float>(picture.Height());
    const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + size.x, from.y + size.y};
    if (ImGui::InvisibleButton("##picture", size)) ImGui::OpenPopup("##whole");
    NameItem(name.empty() ? "Picture" : name);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    Tooltip(name.empty() ? "Click to see it whole" : (name + "\nClick to see it whole").c_str());
    ImGui::GetWindowDrawList()->AddImageRounded(TextureOf(picture), from, to, {0, 0}, {1, 1}, IM_COL32_WHITE, Px(metric::kSmallCorner));
    ImGui::GetWindowDrawList()->AddRect(from, to, color::kLine, Px(metric::kSmallCorner));
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    if (ImGui::BeginPopup("##whole")) {
        const float fit = std::min({1.0f, screen->WorkSize.x * 0.9f / wide, screen->WorkSize.y * 0.9f / high});
        ImGui::Image(TextureOf(picture), {wide * fit, high * fit});
        if (ImGui::IsItemClicked()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void EntryView::DrawPictures(const std::vector<std::string>& pictures, float width) {
    for (size_t i = 0; i < pictures.size(); ++i) {
        const LiveTexture* picture = m_pictures.Get(m_app.host, pictures[i]);
        if (!picture) continue;
        ImGui::PushID(static_cast<int>(i));
        DrawPicture(*picture, SizeIn(*picture, std::min(width, Px(kThumbnail))), "");
        ImGui::PopID();
    }
}

void EntryView::DrawThumbnails(const std::vector<const LiveTexture*>& pictures, float width) {
    const float height = ImFloor(Px(kWorkPicture)), left = ImGui::GetCursorPosX(), top = ImGui::GetCursorPosY() + Px(metric::kGap);
    float x = 0;
    for (size_t i = 0; i < pictures.size(); ++i) {
        const LiveTexture* picture = pictures[i];
        if (!picture) continue;
        const float wide = std::min(ImFloor(height * static_cast<float>(picture->Width()) / static_cast<float>(picture->Height())), width);
        if (x > 0 && x + wide > width) break; // the rest is in the opened step
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetCursorPos({left + x, top});
        DrawPicture(*picture, {wide, height}, "");
        ImGui::PopID();
        x += wide + Px(metric::kGap);
    }
    ImGui::SetCursorPos({left, top + height}); // also for what cannot be read as a picture
    ImGui::Dummy({0, 0});
}

void EntryView::DrawSaidPictures(const ChatEntry& entry, float width) {
    const float left = ImGui::GetCursorPosX();
    int id = 0;
    const auto gap = [&] {
        ImGui::Dummy({0, Px(metric::kGap)});
        ImGui::SetCursorPosX(left);
    };
    for (const std::string& file : entry.drawn.pictures)
        if (const LiveTexture* picture = m_pictures.GetFile(m_app.host, PathFrom(file))) {
            ImGui::PushID(id++);
            gap();
            DrawPicture(*picture, SizeIn(*picture, width), ShortPath(m_app, file));
            ImGui::PopID();
        }
    for (const std::string* base64 : m_toolPictures)
        if (const LiveTexture* picture = m_pictures.Get(m_app.host, *base64)) {
            ImGui::PushID(id++);
            gap();
            DrawPicture(*picture, SizeIn(*picture, width), "");
            ImGui::PopID();
        }
}

void EntryView::DrawInOut(ChatEntry& entry, float width, bool isAll) {
    const ChatEntry::Drawn& drawn = entry.drawn;
    const bool isPython = IsOwnPython(entry.tool), hasColors = isPython || IsShell(entry.tool);
    const float label = Px(36), left = ImGui::GetCursorPosX();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    size_t hidden = 0;
    const auto part = [&](const char* id, const char* title, const std::vector<std::string>& lines, size_t shown, const std::vector<std::vector<Token>>* tokens, ImU32 tint) {
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        draw->AddText(GetFonts().body, TextPx(metric::kTinyText), {corner.x + Px(kBoxPadding), corner.y + Px(kBoxPadding + 2)}, tint, title);
        ImGui::PushID(id);
        ImGui::SetCursorPosX(left + label);
        DrawCode(m_page, "##code", {.lines = &lines, .tokens = tokens, .shown = shown, .hasEdge = false}, width - label);
        const ImVec2 end = ImGui::GetItemRectMax();
        CopyCorner("##copy", corner, end, ImGui::IsMouseHoveringRect(corner, end) ? Joined(lines) : "");
        ImGui::PopID();
        if (shown && lines.size() > shown) hidden += lines.size() - shown;
    };
    if (!drawn.code.empty()) {
        const std::vector<std::vector<Token>> tokens = hasColors ? Tokenize(LanguageNamed(isPython ? "python" : "bash"), drawn.code) : std::vector<std::vector<Token>>();
        part("in", "IN", drawn.code, isAll ? 0 : isPython ? kShownChange : kShownCommand, hasColors ? &tokens : nullptr, color::kFaint);
    }
    if (!drawn.output.empty()) {
        const float y = ImGui::GetCursorScreenPos().y;
        part("out", "OUT", drawn.output, isAll ? 0 : kShownOutput, nullptr, entry.tool.state == State::Failed ? color::kRed : color::kFaint);
        if (!drawn.code.empty()) draw->AddRectFilled({from.x, y}, {from.x + width, y + 1}, color::kLine);
    }
    draw->AddRect(from, {from.x + width, ImGui::GetCursorScreenPos().y}, color::kLine, Px(5));
    ImGui::SetCursorPosX(left);
    DrawMore(entry, hidden);
}

void EntryView::DrawSteps(ChatEntry& entry, float width) {
    std::vector<ChatEntry>& steps = entry.tool.steps;
    const bool isAll = entry.fold == ChatEntry::Fold::Open;
    std::vector<size_t> shown; // what it was told is only in its own conversation
    for (size_t i = 0; i < steps.size(); ++i)
        if (steps[i].kind != Kind::Person) shown.push_back(i);
    const size_t first = isAll || shown.size() <= kShownSteps ? 0 : shown.size() - kShownSteps;
    const float left = ImGui::GetCursorPosX(), indent = Px(16);
    for (size_t place = first; place < shown.size(); ++place) {
        const size_t i = shown[place];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetCursorPosX(left);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::SetCursorPosX(left + indent);
        Prepare(steps[i]);
        if (steps[i].kind == Kind::Tool) DrawTool(steps[i], width - indent);
        else if (steps[i].kind == Kind::Thinking) DrawThinking(steps[i], width - indent);
        else Link(DrawMarkdown(m_page, BlocksOf(steps[i], steps[i].text), width - indent));
        ImGui::GetWindowDrawList()->AddCircleFilled({origin.x + Px(5), origin.y + ReadingLine() / 2}, Px(2.5f), DotTint(steps[i]));
        ImGui::Dummy({0, Px(metric::kGap)});
        ImGui::PopID();
    }
    ImGui::SetCursorPosX(left);
    DrawMore(entry, first);
}

void EntryView::DrawAnswers(const ChatEntry& entry, float width) {
    const float left = ImGui::GetCursorPosX();
    const Json& answers = PartOf(entry.tool.details, "answers");
    for (const Json& question : PartOf(entry.drawn.input, "questions")) {
        const std::string asked = TextOf(question, "question"), answer = TextOf(answers, asked.c_str());
        ImGui::SetCursorPosX(left);
        m_page.Draw({{.text = asked, .tint = color::kMuted}}, width);
        ImGui::SetCursorPosX(left);
        if (!answer.empty()) m_page.Draw({{.text = answer}}, width);
        ImGui::Dummy({0, Px(metric::kGap)});
    }
}

void EntryView::DrawToolBody(ChatEntry& entry, float width) {
    const ChatEntry::Drawn& drawn = entry.drawn;
    const ToolUse& tool = entry.tool;
    const bool isAll = entry.fold == ChatEntry::Fold::Open;
    const float left = ImGui::GetCursorPosX();
    ImGui::Dummy({0, Px(metric::kGap)});
    ImGui::SetCursorPosX(left);
    if (!drawn.diff.empty()) {
        DrawDiff(m_page, "##diff", drawn.diff, LanguageOf(FileOf(drawn.input)), isAll ? 0 : kShownChange, width);
        ImGui::SetCursorPosX(left);
        DrawMore(entry, drawn.diff.size() > kShownChange && !isAll ? drawn.diff.size() - kShownChange : 0);
        ImGui::SetCursorPosX(left);
        if (tool.state == State::Failed) m_page.Draw({{.text = tool.output, .tint = color::kRed}}, width);
    } else if (tool.name == "TodoWrite") {
        for (const Json& each : PartOf(drawn.input, "todos")) {
            const std::string status = TextOf(each, "status"), text = TextOf(each, "content");
            const bool isDone = status == "completed", isNow = status == "in_progress";
            ImGui::SetCursorPosX(left);
            m_page.Draw({{.text = isDone ? icon::kCircleCheck : isNow ? icon::kCircleDot : icon::kCircle, .tint = isDone ? color::kGreen : isNow ? color::kBlue : color::kFaint},
                         {.text = "  "}, {.text = text, .tint = isDone ? color::kMuted : color::kText, .isStruck = isDone}}, width);
        }
    } else if (tool.name == "AskUserQuestion") {
        DrawAnswers(entry, width);
    } else if (tool.name == "ExitPlanMode") {
        Link(DrawMarkdown(m_page, BlocksOf(entry, TextOf(drawn.input, "plan")), width));
    } else if (tool.name == "Task" || tool.name == "Agent") {
        const bool hasSteps = HasSteps(tool) && show != EntryShow::Work; // the work has them as rows of their own
        if (hasSteps) DrawSteps(entry, width);
        ImGui::SetCursorPosX(left);
        if (isAll || (!hasSteps && !drawn.output.empty())) DrawInOut(entry, width, isAll);
    } else if (OnlyLooks(tool)) {
        if (!drawn.output.empty()) DrawCode(m_page, "##output", {.lines = &drawn.output}, width);
    } else {
        DrawInOut(entry, width, isAll);
    }
    ImGui::SetCursorPosX(left);
    DrawPictures(tool.pictures, width);
}

void EntryView::DrawToolTitle(ChatEntry& entry, float width, bool hasBody, bool isOpen) {
    const ToolLook& look = entry.drawn.look;
    const std::vector<DiffLine>& diff = entry.drawn.diff;
    const bool isRefused = entry.tool.state == State::Refused;
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const std::string added = std::format("  +{}", CountOf(diff, DiffLine::Kind::Added)), removed = std::format("  -{}", CountOf(diff, DiffLine::Kind::Removed));
    std::vector<TextPiece> pieces = {{.text = look.name, .tint = isRefused ? color::kMuted : color::kText, .face = GetFonts().bold}};
    if (!look.what.empty()) pieces.push_back({.text = "  "}), pieces.push_back({.text = look.what, .tint = isRefused ? color::kFaint : color::kText, .link = look.link});
    if (!look.note.empty()) pieces.push_back({.text = "  "}), pieces.push_back({.text = look.note, .tint = color::kFaint, .size = metric::kSmallText});
    if (CountOf(diff, DiffLine::Kind::Added)) pieces.push_back({.text = added, .tint = color::kGreen, .size = metric::kSmallText});
    if (CountOf(diff, DiffLine::Kind::Removed)) pieces.push_back({.text = removed, .tint = color::kRed, .size = metric::kSmallText});
    if (isRefused) pieces.push_back({.text = "  not done", .tint = color::kFaint, .size = metric::kSmallText});
    const float arrow = hasBody ? Px(metric::kTwistie) : 0;
    Link(m_page.Draw(pieces, width - arrow));
    if (!hasBody) return;
    const ImVec2 back = ImGui::GetCursorPos(), corner{from.x + width - arrow, ImGui::GetCursorScreenPos().y};
    const auto turn = [&] { entry.fold = isOpen ? ChatEntry::Fold::Closed : look.isClosed ? ChatEntry::Fold::Open : show == EntryShow::Work ? ChatEntry::Fold::Part : ChatEntry::Fold::Own; };
    ImGui::SetCursorScreenPos({corner.x, from.y});
    if (ImGui::InvisibleButton("##fold", {arrow, ReadingLine()})) turn();
    NameItem("Fold " + look.name);
    ImGui::GetWindowDrawList()->AddText({corner.x + Px(3), from.y + Px(1)}, ImGui::IsItemHovered() ? color::kText : color::kFaint, isOpen ? icon::kChevronDown : icon::kChevronRight);
    // The whole row opens it, apart from the name of a file, which opens the file.
    const bool isOver = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(from, corner) && !ImGui::IsAnyItemHovered();
    if (isOver && look.link.empty() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !m_page.HasSelection()) turn();
    ImGui::SetCursorPos(back);
    ImGui::Dummy({0, 0});
}

void EntryView::DrawTool(ChatEntry& entry, float width) {
    const ChatEntry::Drawn& drawn = entry.drawn;
    const ToolUse& tool = entry.tool;
    const float left = ImGui::GetCursorPosX();
    const bool hasBody = !drawn.diff.empty() || HasSteps(tool) || !drawn.output.empty() || !tool.pictures.empty() || (!drawn.code.empty() && !OnlyLooks(tool));
    const bool isInQuestion = tool.state == State::Asking && tool.name != "ExitPlanMode"; // the box below shows the same, with the answers
    const bool isInWork = show == EntryShow::Work; // a step is one line there until the person opens it, so that the others stay in their places
    const bool opensItself = !isInQuestion && !isInWork && (!drawn.look.isClosed || tool.state == State::Failed || !tool.pictures.empty());
    const bool isOpen = hasBody && (entry.fold == ChatEntry::Fold::Own ? opensItself : entry.fold != ChatEntry::Fold::Closed);
    DrawToolTitle(entry, width, hasBody, isOpen);
    if (isInWork && !isOpen && !tool.pictures.empty()) {
        ImGui::SetCursorPosX(left);
        std::vector<const LiveTexture*> pictures;
        for (const std::string& picture : tool.pictures) pictures.push_back(m_pictures.Get(m_app.host, picture));
        DrawThumbnails(pictures, width);
    }
    if (isInWork && IsOfAgent(tool) && !isOpen) return; // what it does now, and the button that stops it, are in the list of the agents
    if (!tool.progress.empty() && (tool.state == State::Working || !tool.task.empty())) {
        ImGui::SetCursorPosX(left);
        m_page.Draw({{.text = tool.progress, .tint = color::kMuted, .size = metric::kSmallText}}, width);
    }
    if (!tool.task.empty()) {
        ImGui::SetCursorPosX(left);
        if (TextButton(icon::kSquare, "Stop this task")) m_action = {EntryAction::Kind::StopTask, tool.task, 0};
    }
    if (!isOpen) return;
    ImGui::SetCursorPosX(left);
    ImGui::BeginGroup();
    DrawToolBody(entry, width);
    ImGui::EndGroup();
}

void EntryView::DrawReads(const EntryRow& row, float width) {
    bool& isOpen = row.entry->drawn.showsReads;
    std::vector<std::string> files;
    for (ChatEntry* read : row.reads) {
        Prepare(*read);
        if (std::ranges::find(files, read->drawn.look.what) == files.end()) files.push_back(read->drawn.look.what);
    }
    const float left = ImGui::GetCursorPosX(), arrow = Px(metric::kTwistie);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const std::string what = files.size() == 1 ? files.front() : std::format("{} files", files.size()), times = files.size() == 1 ? std::format("  {} times", row.reads.size()) : "";
    m_page.Draw({{.text = "Read", .face = GetFonts().bold}, {.text = "  "}, {.text = what}, {.text = times, .tint = color::kFaint, .size = metric::kSmallText}}, width - arrow);
    const float below = ImGui::GetCursorPosY(), height = std::max(ImGui::GetItemRectSize().y, ReadingLine());
    ImGui::SetCursorScreenPos(from);
    if (ImGui::InvisibleButton("##reads", {width, height})) isOpen = !isOpen;
    NameItem("Read " + what);
    const bool isOver = ImGui::IsItemHovered();
    if (isOver) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    Tooltip(isOpen ? "Hide the files" : "Show the files");
    ImGui::GetWindowDrawList()->AddText({from.x + width - arrow + Px(3), from.y + Px(1)}, isOver ? color::kText : color::kFaint, isOpen ? icon::kChevronDown : icon::kChevronRight);
    ImGui::SetCursorPos({left, below});
    if (!isOpen) return;
    for (const ChatEntry* read : row.reads) {
        const ToolLook& look = read->drawn.look;
        ImGui::SetCursorPosX(left);
        Link(m_page.Draw({{.text = look.what, .tint = color::kMuted, .size = metric::kSmallText, .link = look.link}, {.text = look.note.empty() ? "" : "  " + look.note, .tint = color::kFaint, .size = metric::kSmallText}}, width));
    }
}

void EntryView::DrawStart(ChatEntry& entry, float width) {
    const auto [start, hidden] = StartOf(entry.text);
    const float left = ImGui::GetCursorPosX();
    const bool isAll = entry.fold == ChatEntry::Fold::Open;
    if (isAll || !hidden) {
        Link(DrawMarkdown(m_page, BlocksOf(entry, entry.text), width));
    } else {
        if (entry.drawn.start.empty()) entry.drawn.start = ReadMarkdown(start);
        Link(DrawMarkdown(m_page, entry.drawn.start, width));
    }
    ImGui::SetCursorPosX(left);
    if (hidden) DrawMore(entry, isAll ? 0 : hidden);
    std::vector<const LiveTexture*> pictures;
    for (const std::string& file : entry.drawn.pictures)
        if (const LiveTexture* picture = m_pictures.GetFile(m_app.host, PathFrom(file))) pictures.push_back(picture);
    if (pictures.empty()) return;
    ImGui::SetCursorPosX(left);
    DrawThumbnails(pictures, width);
}

void EntryView::DrawThinking(ChatEntry& entry, float width) {
    const bool isOpen = entry.fold == ChatEntry::Fold::Open, canOpen = !entry.text.empty();
    const std::string title = entry.isLive ? "Thinking..." : entry.seconds >= 1 ? std::format("Thought for {:.0f}s", entry.seconds) : "Thought";
    const std::string arrow = canOpen ? std::string("  ") + (isOpen ? icon::kChevronDown : icon::kChevronRight) : "";
    const float left = ImGui::GetCursorPosX();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    m_page.Draw({{.text = title, .tint = color::kMuted, .face = GetSlantedFaces().normal}, {.text = arrow, .tint = color::kFaint}}, width);
    const float titleWidth = std::max(ImGui::GetItemRectSize().x, Px(metric::kField)), below = ImGui::GetCursorPosY();
    if (!canOpen) return;
    ImGui::SetCursorScreenPos(from);
    if (ImGui::InvisibleButton("##thought", {titleWidth, ReadingLine()})) entry.fold = isOpen ? ChatEntry::Fold::Own : ChatEntry::Fold::Open;
    NameItem("Thought");
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetCursorPos({left, below});
    if (isOpen) m_page.Draw({{.text = entry.text, .tint = color::kMuted}}, width);
}

void EntryView::DrawRelayed(ChatEntry& entry, float width) {
    const bool isOpen = entry.fold == ChatEntry::Fold::Open;
    const float left = ImGui::GetCursorPosX();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const std::string arrow = std::string("  ") + (isOpen ? icon::kChevronDown : icon::kChevronRight);
    m_page.Draw({{.text = entry.from, .face = GetFonts().bold}, {.text = "  "}, {.text = HeadlineOf(entry.text), .tint = color::kMuted}, {.text = arrow, .tint = color::kFaint}}, width);
    const ImVec2 size = ImGui::GetItemRectSize();
    const float below = ImGui::GetCursorPosY();
    ImGui::SetCursorScreenPos(from);
    if (ImGui::InvisibleButton("##relayed", {std::max(size.x, Px(metric::kField)), std::max(size.y, ReadingLine())})) entry.fold = isOpen ? ChatEntry::Fold::Own : ChatEntry::Fold::Open;
    NameItem("From " + entry.from);
    Tooltip(isOpen ? "Hide the message" : "Show the whole message");
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetCursorPos({left, below});
    if (isOpen) Link(DrawMarkdown(m_page, BlocksOf(entry, ReportText(entry.text)), width));
}

// ─── What the person wrote ──────────────────────────────────────────────────

int DrawAttachments(App& app, PictureShelf& pictures, const std::vector<Attachment>& attachments, float width, bool canRemove) {
    int removed = -1;
    const float left = ImGui::GetCursorPosX(), gap = Px(metric::kGap), right = ImGui::GetCursorScreenPos().x + width, close = Px(kChipClose), textFrom = Px(24);
    float x = ImGui::GetCursorScreenPos().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < attachments.size(); ++i) {
        const Attachment& attachment = attachments[i];
        const bool isFile = attachment.kind == Attachment::Kind::File;
        const LiveTexture* picture = attachment.kind == Attachment::Kind::Picture ? pictures.Get(app.host, attachment.data) : nullptr;
        const char* image = isFile ? icon::kFileText : attachment.kind == Attachment::Kind::Text ? icon::kScan : icon::kImage;
        const float height = Px(picture ? kChipPicture : metric::kRow), text = std::min(ImGui::CalcTextSize(attachment.name.c_str()).x, Px(kLongestChip));
        const float chip = picture ? height * static_cast<float>(picture->Width()) / static_cast<float>(picture->Height()) : textFrom + text + Px(6) + (canRemove ? close : 0);
        if (i && x + chip <= right) ImGui::SameLine(0, gap);
        else ImGui::SetCursorPosX(left);
        const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + chip, from.y + height}, mouse = ImGui::GetMousePos();
        ImGui::PushID(static_cast<int>(i));
        ImGui::InvisibleButton("##chip", {chip, height});
        const bool isOver = ImGui::IsItemHovered();
        const bool isOverClose = isOver && canRemove && mouse.x > to.x - close && (!picture || mouse.y < from.y + close);
        if (ImGui::IsItemClicked() && isOverClose) removed = static_cast<int>(i);
        else if (ImGui::IsItemClicked() && isFile) OpenLink(app, attachment.text);
        if (!isOverClose) Tooltip(isFile ? attachment.text.c_str() : attachment.name.c_str());
        if (picture) {
            draw->AddImageRounded(TextureOf(*picture), from, to, {0, 0}, {1, 1}, IM_COL32_WHITE, Px(metric::kSmallCorner));
            if (canRemove && isOver) draw->AddRectFilled({to.x - close, from.y}, {to.x, from.y + close}, IM_COL32(0, 0, 0, 170), Px(3)), draw->AddText({to.x - close + Px(1), from.y}, IM_COL32_WHITE, icon::kX);
        } else {
            const float y = from.y + ImFloor((height - ImGui::GetFontSize()) / 2), end = from.x + textFrom + text;
            draw->AddRect(from, to, color::kLine, Px(metric::kSmallCorner));
            draw->AddText({from.x + Px(metric::kGap), y}, color::kMuted, image);
            ImGui::RenderTextEllipsis(draw, {from.x + textFrom, y}, {end + 1, to.y}, end + 1, attachment.name.c_str(), nullptr, nullptr);
            if (canRemove) draw->AddText({to.x - close, y}, isOverClose ? color::kText : color::kFaint, icon::kX);
        }
        ImGui::PopID();
        x = to.x + gap;
    }
    return removed;
}

void EntryView::DrawCopy(const ChatEntry& entry, ImVec2 from, ImVec2 to) {
    if (!IsOver(from, to)) return;
    const float side = Px(metric::kAction);
    // A box of code at the start has a button of its own in the same corner.
    const bool startsWithCode = !entry.drawn.blocks.empty() && entry.drawn.blocks.front().kind == MarkBlock::Kind::Code;
    const ImVec2 back = ImGui::GetCursorPos(), corner{to.x - side - (startsWithCode ? side + Px(2 * metric::kGap) : 0), from.y + (startsWithCode ? Px(6) : 0)};
    ImGui::SetCursorScreenPos(corner);
    ImGui::GetWindowDrawList()->AddRectFilled(corner, {corner.x + side, corner.y + side}, color::kSurface, Px(metric::kSmallCorner));
    if (CopyButton("copy", "Copy this message")) ImGui::SetClipboardText(ReportText(entry.text).c_str());
    ImGui::SetCursorPos(back);
}

void EntryView::DrawAnswerEnd(const std::vector<ChatEntry>& entries, size_t index) {
    if (CopyButton("copy-answer", "Copy the whole answer")) {
        size_t first = index;
        while (first > 0 && entries[first - 1].kind != Kind::Person) --first;
        std::string answer;
        for (size_t i = first; i <= index; ++i)
            if (entries[i].kind == Kind::Text) answer += (answer.empty() ? "" : "\n\n") + entries[i].text;
        ImGui::SetClipboardText(answer.c_str());
    }
    if (!entries[index].time || !GetSettings().On("agent.timestamps")) return;
    ImGui::SameLine(0, Px(metric::kGap));
    PushText(nullptr, metric::kTinyText);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImFloor((Px(metric::kAction) - ImGui::GetFontSize()) / 2));
    Tinted(ClockText(entries[index].time).c_str(), color::kFaint);
    ImGui::PopFont();
}

void EntryView::DrawPersonTools(const ChatEntry& entry, ImVec2 from, ImVec2 to, size_t index) {
    using Do = EntryAction::Kind;
    if (IsOver(from, to) || ImGui::IsPopupOpen("##back")) {
        const ImVec2 corner{to.x - Px((canGoBack ? 2 : 1) * metric::kAction + 6), from.y + Px(metric::kGap)};
        ImGui::SetCursorScreenPos(corner);
        ImGui::GetWindowDrawList()->AddRectFilled(corner, {to.x - Px(metric::kGap), corner.y + Px(metric::kAction)}, kPersonBox);
        if (CopyButton("copy", "Copy this message")) ImGui::SetClipboardText(entry.text.c_str());
        if (canGoBack) ImGui::SameLine(0, Px(2));
        if (canGoBack && IconButton("back", icon::kUndo2, "Go back to this message")) ImGui::OpenPopup("##back");
    }
    if (!BeginMenuPopup("##back")) return;
    if (MenuEntry("Fork the conversation from here", icon::kGitBranch)) m_action = {Do::Fork, "", index};
    if (MenuEntry("Rewind the conversation to here", icon::kUndo2)) m_action = {Do::Rewind, "", index};
    if (MenuEntry("Rewind the files to here", icon::kFiles)) m_action = {Do::RewindFiles, "", index};
    if (MenuEntry("Rewind the conversation and the files", icon::kHistory)) m_action = {Do::RewindBoth, "", index};
    ImGui::EndPopup();
}

void EntryView::DrawPerson(ChatEntry& entry, float width, size_t index) {
    const float pad = Px(kBoxPadding), left = ImGui::GetCursorPosX();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    draw->ChannelsSplit(2); // the box is behind, and its height is known only at the end
    draw->ChannelsSetCurrent(1);
    ImGui::SetCursorPos({left + pad, ImGui::GetCursorPosY() + pad});
    ImGui::BeginGroup();
    if (!entry.attachments.empty()) {
        DrawAttachments(m_app, m_pictures, entry.attachments, width - 2 * pad, false);
        ImGui::Dummy({0, Px(metric::kGap)});
    }
    const std::vector<std::string> lines = LinesOf(entry.text);
    const bool isLong = lines.size() > kShownPerson, isShort = isLong && entry.fold != ChatEntry::Fold::Open;
    const std::string shown = isShort ? Joined({lines.begin(), lines.begin() + kShownPerson}) : entry.text;
    if (!shown.empty()) m_page.Draw({{.text = std::string_view(shown).substr(0, shown.size() - (isShort ? 1 : 0))}}, width - 2 * pad);
    if (isLong) DrawMore(entry, isShort ? lines.size() - kShownPerson : 0);
    if (!entry.from.empty()) m_page.Draw({{.text = entry.from, .tint = color::kFaint}}, width - 2 * pad);
    if (!entry.note.empty()) m_page.Draw({{.text = "The assistant adds: ", .tint = color::kBlue, .face = GetFonts().bold}, {.text = entry.note, .tint = color::kBlue}}, width - 2 * pad);
    ImGui::EndGroup();
    const ImVec2 to{from.x + width, ImGui::GetItemRectMax().y + pad};
    draw->ChannelsSetCurrent(0);
    draw->AddRectFilled(from, to, kPersonBox, Px(metric::kCorner));
    draw->AddRect(from, to, color::kLine, Px(metric::kCorner));
    draw->ChannelsMerge();
    DrawPersonTools(entry, from, to, index);
    ImGui::SetCursorScreenPos({from.x, to.y});
    if (show != EntryShow::Chat || !m_work) return;
    // What Claude did for it is in the work, and this line goes there.
    ImGui::Dummy({0, Px(2)});
    ImGui::SetCursorScreenPos({from.x, ImGui::GetCursorScreenPos().y});
    ImGui::PushStyleColor(ImGuiCol_Text, color::kFaint);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    PushText(nullptr, metric::kSmallText);
    const std::string label = Labeled(icon::kActivity, std::format("{} step{} of work", m_work, m_work == 1 ? "" : "s"));
    if (ImGui::Button((label + "###work").c_str())) m_action = {EntryAction::Kind::ShowWork, "", index};
    ImGui::PopFont();
    ImGui::PopStyleColor(2);
    NameItem("Work of this message");
    Tooltip("What the agent did for this message, in the work");
}

void EntryView::DrawTurn(ChatEntry& entry, float width, size_t index) {
    const float height = Px(kTurn), fold = entry.drawn.showsSteps ? Px(metric::kTwistie) : 0;
    const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + width - fold, from.y + height};
    if (fold > 0) { // opened from the chat, by the line that says how many steps it has
        ImGui::SetCursorScreenPos({to.x, from.y});
        if (ImGui::InvisibleButton("##steps", {fold, height})) entry.drawn.showsSteps = false;
        NameItem("Hide the other steps");
        Tooltip("Show only the texts, pictures, edits and reads of this turn");
        ImGui::GetWindowDrawList()->AddText({to.x + Px(3), from.y + ImFloor((height - ImGui::GetFontSize()) / 2)}, ImGui::IsItemHovered() ? color::kText : color::kFaint, icon::kChevronDown);
        ImGui::SetCursorScreenPos(from);
    }
    if (ImGui::InvisibleButton("##turn", {width - fold, height})) m_action = {EntryAction::Kind::ShowMessage, "", index};
    const std::string_view text = std::string_view(entry.text).substr(0, entry.text.find('\n'));
    NameItem("Turn " + std::string(text));
    Tooltip("Your message. Click to see it in the chat");
    const bool isOver = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (isOver) draw->AddRectFilled(from, to, color::kHover, Px(metric::kSmallCorner));
    if (index > 0) draw->AddLine(from, {to.x, from.y}, color::kLine);
    PushText(nullptr, metric::kSmallText);
    const float y = from.y + ImFloor((height - ImGui::GetFontSize()) / 2), right = to.x - Px(metric::kGap);
    draw->AddText({from.x + Px(kDotCenter) - ImGui::CalcTextSize(icon::kMessageSquare).x / 2, y}, color::kFaint, icon::kMessageSquare);
    ImGui::PushStyleColor(ImGuiCol_Text, isOver ? color::kText : color::kMuted);
    ImGui::RenderTextEllipsis(draw, {from.x + Px(kGutter), y}, {right, to.y}, right, text.data(), text.data() + text.size(), nullptr);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// ─── All of them ────────────────────────────────────────────────────────────

void EntryView::DrawDot(const EntryRow& row, bool isFirst, bool isLast, float top, float bottom) {
    const ChatEntry& entry = row.reads.empty() ? *row.entry : *row.reads.back();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float x = ImGui::GetCursorScreenPos().x + Px(kDotCenter), y = top + Px(kStepPadding) + ReadingLine() / 2;
    const float from = isFirst ? y : top, to = isLast ? y : bottom;
    if (to > from) draw->AddRectFilled({x - 0.5f, from}, {x + 0.5f, to}, color::kLine);
    const bool isAlive = entry.isLive || (entry.kind == Kind::Tool && (entry.tool.state == State::Writing || entry.tool.state == State::Working));
    const float pulse = isAlive ? 0.55f + 0.45f * static_cast<float>(std::sin(ImGui::GetTime() * 5)) : 1;
    if (!m_hasFaces) {
        draw->AddCircleFilled({x, y}, Px(kDotRadius + 2), color::kPanel);
        draw->AddCircleFilled({x, y}, Px(kDotRadius), ImGui::GetColorU32(DotTint(entry), pulse));
        return;
    }
    // The face of who did it, and a small dot at its corner for how the step went.
    const float size = Px(kFace);
    const std::string name = row.agent ? AgentNameOf(row.agent->tool) : "";
    draw->AddCircleFilled({x, y}, size / 2 + Px(2), color::kPanel);
    DrawFace(draw, {x, y}, size, row.agent ? FaceOf(name) : MainFace());
    const ImVec2 corner{x + size / 2 - Px(1), y + size / 2 - Px(1)};
    draw->AddCircleFilled(corner, Px(3.5f), color::kPanel);
    draw->AddCircleFilled(corner, Px(2.5f), ImGui::GetColorU32(DotTint(entry), pulse));
    ImGui::SetCursorScreenPos({x - size / 2, y - size / 2});
    ImGui::InvisibleButton("##face", {size, size});
    NameItem(row.agent ? "Face of " + name : "Face of the conversation");
    std::string doing = "This conversation";
    if (row.agent) {
        const auto running = agents ? std::ranges::find(*agents, row.agent->tool.id, &RunningAgent::tool) : std::vector<RunningAgent>::const_iterator();
        doing = !agents || running == agents->end() ? "It ended" : running->doing.empty() ? "Working" : running->doing;
    }
    Tooltip((row.agent ? name + "\n" + doing : doing).c_str());
}

std::string EntryView::SpeakerOf(const std::vector<EntryRow>& rows, size_t row) const {
    const ChatEntry *agent = rows[row].agent, *before = row ? rows[row - 1].agent : nullptr;
    if (show != EntryShow::Work || owner || agent == before) return "";
    const std::string name = agent ? AgentNameOf(agent->tool) : "Main";
    return before && AgentNameOf(before->tool) == name ? "" : name;
}

void EntryView::DrawOne(std::vector<ChatEntry>& entries, const EntryRow& row, float width, bool isEnd, const std::string& speaker) {
    ChatEntry& entry = *row.entry;
    const size_t index = row.index;
    const float left = ImGui::GetCursorPosX(), inner = width - Px(kGutter), side = ImGui::GetCursorScreenPos().x + Px(kGutter);
    Prepare(entry);
    ImGui::Dummy({0, Px(kStepPadding)});
    if (!speaker.empty()) { // as high as a line, so that the face stands beside it
        const float below = ImGui::GetCursorPosY() + ReadingLine();
        ImGui::SetCursorPos({left + Px(kGutter), ImGui::GetCursorPosY() + Px(1)});
        PushText(GetFonts().bold, metric::kSmallText);
        Tinted(speaker.c_str(), row.agent ? FaceOf(speaker).tint : color::kMuted);
        NameItem("Steps of " + speaker);
        ImGui::PopFont();
        ImGui::SetCursorPos({left, below});
    }
    const ImVec2 from{side, ImGui::GetCursorScreenPos().y};
    ImGui::SetCursorPosX(left + (IsStep(entry) ? Px(kGutter) : 0));
    ImGui::BeginGroup();
    switch (entry.kind) {
    case Kind::Person: DrawPerson(entry, width, index); break;
    case Kind::Text:
        if (show == EntryShow::Work) {
            DrawStart(entry, inner);
            break;
        }
        Link(DrawMarkdown(m_page, BlocksOf(entry, entry.text), inner));
        DrawSaidPictures(entry, inner);
        break;
    case Kind::Local: Link(DrawMarkdown(m_page, BlocksOf(entry, entry.text), inner)); break;
    case Kind::Thinking: DrawThinking(entry, inner); break;
    case Kind::Relayed: DrawRelayed(entry, inner); break;
    case Kind::Tool: row.reads.empty() ? DrawTool(entry, inner) : DrawReads(row, inner); break;
    case Kind::Notice: m_page.Draw({{.text = entry.text, .tint = color::kMuted, .size = metric::kSmallText}}, inner, ReadingLine()); break;
    case Kind::Problem: m_page.Draw({{.text = entry.text, .tint = color::kRed}}, inner); break;
    }
    if ((entry.kind == Kind::Text && !entry.isLive) || entry.kind == Kind::Relayed) DrawCopy(entry, from, {from.x + inner, ImGui::GetCursorScreenPos().y});
    if (show != EntryShow::Work && !row.agent && isEnd && entry.kind == Kind::Text) {
        ImGui::SetCursorPosX(left + Px(kGutter));
        DrawAnswerEnd(entries, index);
    } else if (entry.time && isEnd && GetSettings().On("agent.timestamps") && (entry.kind == Kind::Person || entry.kind == Kind::Text)) {
        PushText(nullptr, metric::kTinyText);
        Tinted(ClockText(entry.time).c_str(), color::kFaint);
        ImGui::PopFont();
    }
    ImGui::Dummy({0, 0});
    ImGui::EndGroup();
    if (entry.kind == Kind::Person || entry.kind == Kind::Text) NameItem(entry.kind != Kind::Person ? "Answer" : entry.from.empty() ? "Said by you" : "Said by you " + entry.from);
    ImGui::Dummy({0, Px(kStepPadding)});
}

bool EntryView::IsHidden(const ChatEntry& entry, EntryShow show) {
    if (show == EntryShow::Chat) return !IsSaid(entry);
    if (show == EntryShow::Work) return entry.kind != Kind::Person && IsSaid(entry);
    if (!GetSettings().On("agent.focus-view")) return false;
    return entry.kind == Kind::Thinking || (entry.kind == Kind::Tool && (entry.tool.state == State::Done || entry.tool.state == State::Failed));
}

float EntryView::HeightOf(const ChatEntry& entry, EntryShow show) {
    if (IsHidden(entry, show)) return 0;
    if (IsTurn(entry, show)) return Px(kTurn); // the message keeps the height that it has in the chat
    return entry.drawn.height > 0 ? entry.drawn.height : Px(kBeforeMeasured);
}

std::vector<EntryRow> EntryView::RowsOf(std::vector<ChatEntry>& entries, EntryShow show, const std::optional<std::string>& owner) {
    return show == EntryShow::Work ? FeedOf(entries, owner).rows : AllRowsOf(entries, show, owner);
}

WorkFeed EntryView::FeedOf(std::vector<ChatEntry>& entries, const std::optional<std::string>& owner) {
    WorkFeed feed;
    bool isOpen = false; // the turn of the conversation, which the person asked to see whole
    for (EntryRow& row : AllRowsOf(entries, EntryShow::Work, owner)) {
        if (row.entry->kind == Kind::Person) isOpen = row.entry->drawn.showsSteps;
        const bool isWhole = isOpen && !row.agent;
        EntryRow* const last = feed.rows.empty() ? nullptr : &feed.rows.back();
        if (!isWhole && !IsFed(*row.entry)) {
            feed.hidden.push_back(std::move(row));
        } else if (!isWhole && last && last->agent == row.agent && IsPlainRead(*row.entry) && IsPlainRead(*last->entry)) {
            if (last->reads.empty()) last->reads.push_back(last->entry);
            last->reads.push_back(row.entry);
        } else {
            feed.rows.push_back(std::move(row));
        }
    }
    return feed;
}

std::vector<EntryRow> EntryView::AllRowsOf(std::vector<ChatEntry>& entries, EntryShow show, const std::optional<std::string>& owner) {
    std::vector<EntryRow> rows, steps;
    const bool hasOwn = show != EntryShow::Work || !owner || owner->empty();
    for (size_t i = 0; i < entries.size(); ++i) {
        if (hasOwn && !IsHidden(entries[i], show)) rows.push_back({&entries[i], i, nullptr});
        if (show == EntryShow::Work && entries[i].kind == Kind::Tool && IsOfAgent(entries[i].tool)) AddRows(steps, entries[i].tool.steps, i, entries[i]);
    }
    if (owner) std::erase_if(steps, [&](const EntryRow& row) { return AgentNameOf(row.agent->tool) != *owner; });
    if (steps.empty()) return rows;
    // In the order in which they came.
    std::ranges::sort(steps, {}, [](const EntryRow& row) { return row.entry->number; });
    std::vector<EntryRow> merged;
    merged.reserve(rows.size() + steps.size());
    auto step = steps.begin();
    for (const EntryRow& row : rows) {
        for (; step != steps.end() && step->entry->number < row.entry->number; ++step) merged.push_back(*step);
        merged.push_back(row);
    }
    merged.insert(merged.end(), step, steps.end());
    return merged;
}

float EntryView::TopOf(std::vector<ChatEntry>& entries, size_t index, EntryShow show, const std::optional<std::string>& owner) {
    float top = 0;
    for (const EntryRow& row : RowsOf(entries, show, owner)) {
        if (!row.agent && row.index >= index) break;
        top += IsTurn(*row.entry, show) ? Px(kTurn) : row.entry->drawn.height > 0 ? row.entry->drawn.height : Px(kBeforeMeasured);
    }
    return top;
}

size_t EntryView::WorkOf(const std::vector<ChatEntry>& entries, size_t index) {
    size_t work = 0;
    for (size_t i = index + 1; i < entries.size() && entries[i].kind != Kind::Person; ++i) work += IsSaid(entries[i]) ? 0 : 1;
    return work;
}

bool EntryView::IsMeasured(const EntryRow& row, float width, bool isEnd, const std::string& speaker) const {
    const ChatEntry& entry = *row.entry;
    const ChatEntry::Drawn& drawn = entry.drawn;
    return drawn.measured == entry.revision && drawn.width == width && drawn.fold == entry.fold && drawn.view == static_cast<int>(show) && drawn.isEnd == isEnd && drawn.speaker == speaker && drawn.group == GroupOf(row);
}

void EntryView::KeepHeight(const EntryRow& row, float width, float height, bool isEnd, const std::string& speaker) const {
    const ChatEntry& entry = *row.entry;
    ChatEntry::Drawn& drawn = row.entry->drawn;
    drawn.group = GroupOf(row), drawn.height = height,drawn.width = width, drawn.measured = entry.revision, drawn.fold = entry.fold, drawn.view = static_cast<int>(show), drawn.isEnd = isEnd, drawn.speaker = speaker;
}

float EntryView::KnownHeight(const ChatEntry& entry) const { return IsTurn(entry, show) ? Px(kTurn) : entry.drawn.height > 0 ? entry.drawn.height : Px(kBeforeMeasured); }

bool EntryView::IsEnd(const std::vector<EntryRow>& rows, size_t row, bool isWorking) {
    return rows[row].entry->kind == Kind::Person || (row + 1 == rows.size() ? !isWorking : rows[row + 1].entry->kind == Kind::Person);
}

EntryView::Heights EntryView::Measure(std::vector<ChatEntry>& entries, float width, bool isWorking, float from, float to) {
    const std::vector<EntryRow> rows = RowsOf(entries, show, owner);
    Heights heights;
    std::vector<float> before(rows.size());
    for (size_t r = 0; r < rows.size(); ++r) before[r] = KnownHeight(*rows[r].entry);
    const ImVec2 back = ImGui::GetCursorPos();
    bool isOpen = false;
    size_t budget = kMeasuredInWork;
    for (size_t r = rows.size(); r-- > 0 && budget > 0;) {
        ChatEntry& entry = *rows[r].entry;
        const bool isEnd = IsEnd(rows, r, isWorking);
        const std::string speaker = SpeakerOf(rows, r);
        if (IsTurn(entry, show) || IsMeasured(rows[r], width, isEnd, speaker)) continue;
        if (!isOpen) { // a window where nothing is seen and nothing hears the mouse
            isOpen = true;
            ImGui::BeginChild("##measure", {width, 1}, 0, ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            ImGui::PushClipRect(corner, corner, false);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
        }
        --budget;
        heights.isFolded |= entry.drawn.view == static_cast<int>(show) && (entry.drawn.fold != entry.fold || (entry.drawn.group ^ GroupOf(rows[r])) == 1);
        ImGui::SetCursorPos({0, 0});
        ImGui::PushID(static_cast<int>(r));
        DrawOne(entries, rows[r], width, isEnd, speaker);
        ImGui::PopID();
        KeepHeight(rows[r], width, ImGui::GetCursorPosY(), isEnd, speaker);
    }
    if (isOpen) {
        ImGui::PopStyleVar();
        ImGui::PopClipRect();
        ImGui::EndChild();
        ImGui::SetCursorPos(back);
    }
    float top = 0;
    for (size_t r = 0; r < rows.size(); ++r) {
        const float height = KnownHeight(*rows[r].entry);
        if (top < from && top + before[r] < to) heights.above += height - before[r]; // one that fills the window grows at its end
        top += before[r], heights.all += height;
    }
    return heights;
}

EntryAction EntryView::Draw(std::vector<ChatEntry>& entries, float width, bool isWorking) {
    m_action = {};
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    const ImVec2 origin = ImGui::GetCursorPos(), screen = ImGui::GetCursorScreenPos();
    const ImRect clip = ImGui::GetCurrentWindow()->ClipRect;
    const ImGuiID ids = ImGui::GetID("##entries");
    const std::vector<EntryRow> rows = RowsOf(entries, show, owner);
    m_hasFaces = std::ranges::any_of(rows, [](const EntryRow& row) { return row.agent != nullptr; });
    // A few that were never seen are measured in each frame, from the end up, so that the scroll bar becomes right. For the
    // work Measure does that.
    std::vector<bool> measures(rows.size(), false);
    size_t budget = show == EntryShow::Work ? 0 : kMeasuredPerFrame;
    for (size_t r = rows.size(); r-- > 0 && budget > 0;)
        if (const ChatEntry& entry = *rows[r].entry; !IsTurn(entry, show) && !IsMeasured(rows[r], width, IsEnd(rows, r, isWorking), SpeakerOf(rows, r))) measures[r] = true, --budget;

    float y = 0, moved = 0;
    for (size_t r = 0; r < rows.size(); ++r) {
        ChatEntry& entry = *rows[r].entry;
        const size_t i = rows[r].index;
        const float top = screen.y + y, known = KnownHeight(entry);
        const bool isSeen = top + known >= clip.Min.y && top <= clip.Max.y;
        if (!firstSeen && top >= clip.Min.y && isSeen) firstSeen = entry.number, firstTop = top - clip.Min.y;
        if (IsTurn(entry, show)) {
            if (isSeen) {
                ImGui::SetCursorPos({origin.x, origin.y + y});
                ImGui::PushOverrideID(ImHashData(&r, sizeof r, ids));
                DrawTurn(entry, width, i);
                ImGui::PopID();
            }
            y += known;
            continue;
        }
        if (isSeen || measures[r] || m_page.IsCopying()) {
            const size_t after = r + 1;
            const ChatEntry::Fold fold = entry.fold;
            const bool hadReads = entry.drawn.showsReads;
            m_page.StartPart(static_cast<uint32_t>(r));
            ImGui::SetCursorPos({origin.x, origin.y + y});
            ImGui::PushOverrideID(ImHashData(&r, sizeof r, ids));
            m_work = show == EntryShow::Chat && entry.kind == Kind::Person ? WorkOf(entries, i) : 0;
            m_toolPictures.clear();
            if (show == EntryShow::Chat && entry.kind == Kind::Text) // the latest few, as one look of the work
                for (size_t back = i; back > 0 && !IsSaid(entries[back - 1]) && m_toolPictures.size() < kChatPictures; --back)
                    for (const std::string& picture : entries[back - 1].tool.pictures | std::views::reverse)
                        if (m_toolPictures.size() < kChatPictures) m_toolPictures.insert(m_toolPictures.begin(), &picture);
            const bool isEnd = IsEnd(rows, r, isWorking);
            const std::string speaker = SpeakerOf(rows, r);
            DrawOne(entries, rows[r], width, isEnd, speaker);
            const float height = ImGui::GetCursorPosY() - origin.y - y;
            if (top + known < clip.Min.y) moved += height - known; // what grows above must not push what is being read
            if (fold == entry.fold && hadReads == entry.drawn.showsReads) KeepHeight(rows[r],width, height, isEnd, speaker); // one that was just opened is measured in the next frame
            if (IsStep(entry)) {
                const bool isLast = after == rows.size() ? !isWorking : !IsStep(*rows[after].entry);
                ImGui::SetCursorScreenPos({screen.x, top});
                DrawDot(rows[r], r == 0 || !IsStep(*rows[r - 1].entry), isLast, top, top + height);
            }
            ImGui::PopID();
            y += height;
        } else {
            y += known;
        }
    }
    ImGui::SetCursorPos({origin.x, origin.y + y});
    ImGui::Dummy({0, 0});
    ImGui::PopStyleVar();
    if (moved != 0) ImGui::SetScrollY(ImGui::GetScrollY() + moved);
    return m_action;
}

} // namespace next
