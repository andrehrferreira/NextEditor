#include "agent/draw_markdown.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr float kCellPadding = 8;
constexpr float kLeastColumn = 48;
constexpr float kUnderTitle = 6;
constexpr float kBetweenPictures = 4;
constexpr ImU32 kBox = IM_COL32(31, 32, 33, 255);
constexpr ImU32 kAdded = IM_COL32(70, 149, 74, 51);
constexpr ImU32 kRemoved = IM_COL32(200, 72, 66, 51);

ImFont* FaceOf(const MarkSpan& span, bool isBold) {
    if (span.isCode) return GetFonts().mono;
    if (span.isItalic) return span.isBold || isBold ? GetSlantedFaces().bold : GetSlantedFaces().normal;
    return span.isBold || isBold ? GetFonts().bold : GetFonts().body;
}

std::vector<TextPiece> PiecesOf(const MarkText& text, float size, ImU32 tint, bool isBold) {
    std::vector<TextPiece> pieces;
    for (const MarkSpan& span : text) {
        const bool isLabel = !span.picture.empty(); // of a picture that is not here
        pieces.push_back({span.text, !span.link.empty() ? color::kBlue : isLabel ? color::kMuted : tint, FaceOf(span, isBold), span.isCode || isLabel ? size - 1 : size, span.isCode || isLabel, span.isStruck, span.link});
    }
    return pieces;
}

float WidthOf(const std::vector<TextPiece>& pieces) {
    float width = 0;
    for (const TextPiece& piece : pieces) width += piece.face->CalcTextSizeA(TextPx(piece.size), FLT_MAX, 0, piece.text.data(), piece.text.data() + piece.text.size()).x + (piece.hasPlate ? Px(8) : 0);
    return width;
}

float PartOf(MarkBlock::Side side) { return side == MarkBlock::Side::Right ? 1.0f : side == MarkBlock::Side::Middle ? 0.5f : 0.0f; }

const Picture* PictureOf(const MarkLook& look, const MarkSpan& span) { return look.picture && !span.picture.empty() ? look.picture(span.picture) : nullptr; }

/// The size that the author gave, or the one of the picture, but never wider than the room.
ImVec2 SizeOf(const MarkSpan& span, const Picture& picture, float room) {
    const float shape = static_cast<float>(picture.height) / static_cast<float>(std::max(picture.width, 1));
    float width = span.width > 1 ? Px(span.width) : span.width > 0 ? room * span.width : span.height > 1 ? Px(span.height) / shape : Px(static_cast<float>(picture.width));
    float height = span.width > 1 && span.height > 1 ? Px(span.height) : width * shape;
    if (width > room) height *= room / width, width = room;
    return {std::max(ImFloor(width), 1.0f), std::max(ImFloor(height), 1.0f)};
}

/// Width of a text in one line, or of its widest picture.
float WidthOf(const MarkText& text, float size, bool isBold, const MarkLook& look, float room) {
    MarkText words;
    float widest = 0;
    for (const MarkSpan& span : text) {
        if (const Picture* picture = PictureOf(look, span)) widest = std::max(widest, SizeOf(span, *picture, room).x);
        else words.push_back(span);
    }
    return std::max(widest, WidthOf(PiecesOf(words, size, 0, isBold)));
}

bool IsBlank(const MarkSpan& span) { return span.text.find_first_not_of(" \n") == std::string::npos; }

/// Pictures that follow each other, side by side for as long as there is room. Returns the link of the one that was pressed.
std::string DrawPictures(const MarkText& text, float room, float part, const MarkLook& look) {
    struct Placed {
        const MarkSpan* span;
        const Picture* picture;
        ImVec2 size;
    };
    std::vector<std::vector<Placed>> rows(1);
    float used = 0;
    for (const MarkSpan& span : text) {
        const Picture* picture = PictureOf(look, span);
        if (!picture) continue;
        const ImVec2 size = SizeOf(span, *picture, room);
        if (!rows.back().empty() && used + size.x > room) rows.emplace_back(), used = 0;
        rows.back().push_back({&span, picture, size});
        used += size.x + Px(kBetweenPictures);
    }
    const ImVec2 start = ImGui::GetCursorScreenPos();
    float y = start.y;
    std::string pressed;
    for (const std::vector<Placed>& row : rows) {
        float width = -Px(kBetweenPictures), height = 0;
        for (const Placed& each : row) width += each.size.x + Px(kBetweenPictures), height = std::max(height, each.size.y);
        float x = start.x + ImFloor((room - width) * part);
        for (const Placed& each : row) {
            const ImVec2 from(x, y + height - each.size.y);
            ImGui::SetCursorScreenPos(from);
            ImGui::Dummy(each.size);
            NameItem(each.span->text);
            const bool isOver = ImGui::IsItemHovered() && !each.span->link.empty();
            if (ImGui::IsItemVisible()) ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(each.picture->view), from, {from.x + each.size.x, from.y + each.size.y});
            if (isOver) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (isOver && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) pressed = each.span->link;
            x += each.size.x + Px(kBetweenPictures);
        }
        y += height + (&row == &rows.back() ? 0 : Px(kBetweenPictures));
    }
    ImGui::SetCursorScreenPos({start.x, y});
    ImGui::Dummy({0, 0});
    return pressed;
}

/// Text with its pictures, which have rows of their own between the words.
std::string DrawSpans(TextPage& page, const MarkLook& look, const MarkText& text, float size, ImU32 tint, bool isBold, float room, float part) {
    const auto isShown = [&](const MarkSpan& span) { return PictureOf(look, span) != nullptr; };
    const auto words = [&](const MarkText& spans) {
        page.Align(part);
        return page.Draw(PiecesOf(spans, size, tint, isBold), room, ReadingLine(size));
    };
    if (std::ranges::none_of(text, isShown)) return words(text);
    std::string pressed;
    const float left = ImGui::GetCursorPosX();
    for (size_t at = 0; at < text.size();) {
        const bool isPicture = isShown(text[at]);
        size_t end = at;
        while (end < text.size() && (isShown(text[end]) == isPicture || (isPicture && IsBlank(text[end])))) ++end;
        MarkText run(text.begin() + static_cast<std::ptrdiff_t>(at), text.begin() + static_cast<std::ptrdiff_t>(end));
        at = end;
        if (!isPicture) { // what is next to a picture has no break of its own
            std::string &first = run.front().text, &last = run.back().text;
            first.erase(0, std::min(first.find_first_not_of(" \n"), first.size()));
            last.erase(last.find_last_not_of(" \n") + 1);
        }
        ImGui::SetCursorPosX(left);
        if (std::string link = isPicture ? DrawPictures(run, room, part, look) : words(run); !link.empty()) pressed = std::move(link);
    }
    return pressed;
}

/// The pieces of a line of code by its colours.
std::vector<TextPiece> CodePieces(const std::string& line, const std::vector<Token>* tokens, ImU32 plain) {
    const TextPiece base{line, plain, GetFonts().mono};
    if (!tokens || tokens->empty()) return {base};
    std::vector<TextPiece> pieces;
    size_t at = 0;
    const auto add = [&](size_t from, size_t to, ImU32 tint) {
        if (to <= from) return;
        TextPiece& piece = pieces.emplace_back(base);
        piece.text = std::string_view(line).substr(from, to - from), piece.tint = tint;
    };
    for (const Token& token : *tokens) {
        const size_t from = std::min(static_cast<size_t>(token.start), line.size()), to = std::min(from + static_cast<size_t>(token.length), line.size());
        if (from < at) continue;
        add(at, from, plain);
        add(from, to, token.kind == TokenKind::Text ? plain : ColorOf(token.kind));
        at = to;
    }
    add(at, line.size(), plain);
    return pieces;
}

float WidestOf(const std::vector<std::string>& lines, size_t count) {
    constexpr float kTab = 4; // letters that a tab is as wide as
    const auto widthOf = [](std::string_view text) { return GetFonts().mono->CalcTextSizeA(TextPx(metric::kText), FLT_MAX, 0, text.data(), text.data() + text.size()).x; };
    const float letter = widthOf("M");
    float widest = 0;
    for (size_t i = 0; i < count; ++i) {
        const float most = static_cast<float>(lines[i].size()) * letter * (lines[i].contains('\t') ? kTab : 1);
        if (most > widest) widest = std::max(widest, widthOf(lines[i])); // the others cannot be wider, and a long file has many
    }
    return widest;
}

/// Box with lines of the same height, that scrolls only sideways, so that the wheel moves the page. `draw` gets each line
/// that is in sight, or all of them when they are copied.
template <typename Line>
void ScrollBox(TextPage& page, const char* id, size_t count, float textWidth, float width, bool hasEdge, Line draw) {
    const float row = ReadingLine(), pad = Px(kCodePadding);
    const bool scrolls = textWidth + 2 * pad > width;
    const float height = static_cast<float>(count) * row + 2 * pad + (scrolls ? ImGui::GetStyle().ScrollbarSize : 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kBox);
    ImGui::PushStyleColor(ImGuiCol_Border, color::kLine);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kSmallCorner));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::SetNextWindowContentSize({std::max(textWidth + 2 * pad, 1.0f), 0});
    const bool isSeen = ImGui::BeginChild(id, {width, height}, hasEdge ? ImGuiChildFlags_Borders : 0, scrolls ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    if (isSeen || page.IsCopying()) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImRect clip = ImGui::GetCurrentWindow()->ClipRect;
        const auto lineAt = [&](float y) { return page.IsCopying() ? count : static_cast<size_t>(std::clamp(std::floor((y - origin.y - pad) / row), 0.0f, static_cast<float>(count))); };
        const size_t first = page.IsCopying() ? 0 : lineAt(clip.Min.y), last = std::min(lineAt(clip.Max.y) + 1, count);
        page.Skip(first);
        for (size_t i = first; i < last; ++i) {
            ImGui::SetCursorScreenPos({origin.x + pad, origin.y + pad + static_cast<float>(i) * row});
            draw(i, row);
        }
        page.Skip(count - std::max(first, last));
    }
    ImGui::EndChild();
}

/// The widths of the columns of a table, without the space around their cells.
std::vector<float> ColumnsOf(const MarkLook& look, const MarkBlock& block, float width) {
    const size_t columns = block.sides.size();
    const float pad = Px(kCellPadding);
    std::vector<float> widths(columns, 0);
    for (const std::vector<MarkText>& row : block.rows)
        for (size_t i = 0; i < std::min(columns, row.size()); ++i) widths[i] = std::max(widths[i], WidthOf(row[i], look.text, block.hasHead && &row == &block.rows.front(), look, width) + 1);
    float wanted = 0;
    for (const float each : widths) wanted += each + 2 * pad;
    if (wanted > width) { // the wide ones give way first
        const float room = std::max(width - 2 * pad * static_cast<float>(columns), Px(kLeastColumn) * static_cast<float>(columns));
        float most = room;
        for (int step = 0; step < 24; ++step) {
            float total = 0;
            for (const float each : widths) total += std::min(each, most);
            if (total <= room) break;
            most *= room / total * 0.98f;
        }
        for (float& each : widths) each = std::min(each, std::max(most, Px(kLeastColumn)));
    }
    return widths;
}

void DrawTable(TextPage& page, const MarkLook& look, const MarkBlock& block, float width, MarkState* state, std::string& pressed) {
    const size_t columns = block.sides.size();
    if (!columns || block.rows.empty()) return;
    // A picture that comes later changes the columns, so tables with pictures, which are short, are measured each time.
    const bool hasPictures = std::ranges::any_of(block.rows, [](const auto& row) { return std::ranges::any_of(row, [](const MarkText& cell) { return std::ranges::any_of(cell, [](const MarkSpan& span) { return !span.picture.empty(); }); }); });
    MarkState own;
    MarkState& kept = state && !hasPictures ? *state : own;
    if (kept.width != width || kept.size != TextPx(look.text) || kept.columns.size() != columns) kept.columns = ColumnsOf(look, block, width), kept.heights.assign(block.rows.size(), 0), kept.width = width, kept.size = TextPx(look.text);
    const std::vector<float>& widths = kept.columns;
    const float pad = Px(kCellPadding), left = ImGui::GetCursorPosX();
    const ImRect clip = ImGui::GetCurrentWindow()->ClipRect;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    float all = 0;
    for (const float each : widths) all += each + 2 * pad;
    float y = ImGui::GetCursorPosY();
    for (size_t r = 0; r < block.rows.size(); ++r) {
        const float screenTop = ImGui::GetCursorScreenPos().y;
        const size_t cells = std::min(columns, block.rows[r].size());
        const bool isHead = r == 0 && block.hasHead, isKnown = kept.heights[r] > 0;
        if (isKnown && !page.IsCopying() && (screenTop > clip.Max.y || screenTop + kept.heights[r] < clip.Min.y)) {
            page.Skip(cells);
            y += kept.heights[r];
            ImGui::SetCursorPos({left, y});
            continue;
        }
        float x = left, bottom = y + ReadingLine(look.text) + Px(8);
        for (size_t i = 0; i < cells; ++i) {
            ImGui::SetCursorPos({x + pad, y + Px(4)});
            if (i) page.Join("\t");
            if (std::string link = DrawSpans(page, look, block.rows[r][i], look.text, color::kText, isHead, widths[i] + 1, PartOf(block.sides[i])); !link.empty()) pressed = std::move(link);
            bottom = std::max(bottom, ImGui::GetCursorPosY() + Px(4));
            x += widths[i] + 2 * pad;
        }
        ImGui::SetCursorPos({left, bottom});
        if (r) draw->AddRectFilled({origin.x, screenTop}, {origin.x + all, screenTop + 1}, color::kLine);
        kept.heights[r] = bottom - y;
        y = bottom;
        ImGui::Dummy({0, 0});
        ImGui::SetCursorPos({left, y});
    }
    draw->AddRect(origin, {origin.x + all, ImGui::GetCursorScreenPos().y}, color::kLine, Px(metric::kSmallCorner));
    ImGui::Dummy({0, 0});
    ImGui::SetCursorPos({left, y});
}

} // namespace

void CopyCorner(const char* id, ImVec2 from, ImVec2 to, const std::string& text) {
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) || !ImGui::IsMouseHoveringRect(from, to)) return;
    const ImVec2 back = ImGui::GetCursorPos();
    const float size = Px(metric::kAction);
    // Over the box, which is a window of its own, so the button is one too.
    ImGui::SetCursorScreenPos({to.x - size - Px(6), from.y + Px(6)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
    ImGui::BeginChild(id, {size, size}, 0, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    if (IconButton("copy", icon::kCopy, "Copy")) ImGui::SetClipboardText(text.c_str());
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::SetCursorPos(back);
}

void DrawCode(TextPage& page, const char* id, const CodeBox& box, float width) {
    const std::vector<std::string>& lines = *box.lines;
    const size_t count = box.shown ? std::min(box.shown, lines.size()) : lines.size();
    const float numbers = box.number ? ImGui::CalcTextSize(std::to_string(box.number + static_cast<int>(count)).c_str()).x + Px(16) : 0;
    ScrollBox(page, id, count, WidestOf(lines, count) + numbers, width, box.hasEdge, [&](size_t i, float row) {
        if (box.number) {
            const std::string number = std::to_string(box.number + static_cast<int>(i));
            ImGui::GetWindowDrawList()->AddText(GetFonts().mono, TextPx(metric::kSmallText), {ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + Px(1)}, color::kFaint, number.c_str());
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + numbers);
        }
        page.Draw(CodePieces(lines[i], box.tokens && i < box.tokens->size() ? &(*box.tokens)[i] : nullptr, color::kText), 0, row);
    });
}

void DrawDiff(TextPage& page, const char* id, const std::vector<DiffLine>& lines, const Language& language, size_t shown, float width) {
    const size_t count = shown ? std::min(shown, lines.size()) : lines.size();
    float widest = 0;
    int largest = 0;
    std::vector<std::string> texts;
    for (size_t i = 0; i < count; ++i) texts.push_back(lines[i].text), largest = std::max({largest, lines[i].before, lines[i].after});
    widest = WidestOf(texts, count);
    const std::vector<std::vector<Token>> tokens = Tokenize(language, texts);
    const float digits = GetFonts().mono->CalcTextSizeA(TextPx(metric::kSmallText), FLT_MAX, 0, std::to_string(largest).c_str()).x;
    const float numbers = digits + Px(10), sign = Px(16);
    ScrollBox(page, id, count, widest + numbers + sign, width, true, [&](size_t i, float row) {
        const DiffLine& line = lines[i];
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float edge = ImGui::GetWindowPos().x, right = edge + ImGui::GetWindowWidth();
        if (line.kind == DiffLine::Kind::Gap) {
            if (line.text.empty()) draw->AddRectFilled({edge, at.y + row / 2}, {right, at.y + row / 2 + 1}, color::kLine);
            return void(page.Draw({{.text = line.text, .tint = color::kMuted, .face = GetFonts().bold}}, 0, row));
        }
        const bool isAdded = line.kind == DiffLine::Kind::Added, isRemoved = line.kind == DiffLine::Kind::Removed;
        if (isAdded || isRemoved) draw->AddRectFilled({edge, at.y}, {right, at.y + row}, isAdded ? kAdded : kRemoved);
        const std::string number = std::to_string(isRemoved || !line.after ? line.before : line.after);
        const float numberWidth = GetFonts().mono->CalcTextSizeA(TextPx(metric::kSmallText), FLT_MAX, 0, number.c_str()).x;
        draw->AddText(GetFonts().mono, TextPx(metric::kSmallText), {at.x + digits - numberWidth, at.y + Px(1)}, color::kFaint, number.c_str());
        if (isAdded || isRemoved) draw->AddText(GetFonts().mono, TextPx(metric::kText), {at.x + numbers, at.y + ImFloor((row - TextPx(metric::kText)) / 2)}, isAdded ? color::kGreen : color::kRed, isAdded ? "+" : "-");
        ImGui::SetCursorScreenPos({at.x + numbers + sign, at.y});
        page.Draw(CodePieces(line.text, i < tokens.size() ? &tokens[i] : nullptr, color::kText), 0, row);
    });
}

float SpaceAbove(const MarkLook& look, const MarkBlock* before, const MarkBlock& block) {
    if (!before) return 0;
    if (block.kind == MarkBlock::Kind::Item && before->kind == MarkBlock::Kind::Item) return Px(look.betweenItems);
    return Px(block.kind == MarkBlock::Kind::Heading ? look.beforeHeading : look.between);
}

std::string DrawMarkBlock(TextPage& page, const MarkLook& look, const MarkBlock* before, const MarkBlock& block, float width, MarkState* state) {
    const float left = ImGui::GetCursorPosX(), above = ImGui::GetCursorScreenPos().y;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool isItem = block.kind == MarkBlock::Kind::Item;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + SpaceAbove(look, before, block));
    const float quote = Px(look.quoteIndent) * static_cast<float>(block.quotes), indent = quote + Px(look.listIndent) * static_cast<float>(block.depth), room = std::max(width - indent, Px(kLeastColumn));
    ImGui::SetCursorPosX(left + indent);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    std::string link;
    const auto text = [&](float size, ImU32 tint, bool isBold, float space) { link = DrawSpans(page, look, block.text, size, tint, isBold, space, PartOf(block.side)); };
    switch (block.kind) {
    case MarkBlock::Kind::Heading:
        text(look.headings[static_cast<size_t>(std::clamp(block.level, 1, 6) - 1)], color::kText, true, room);
        if (look.hasTitleLines && block.level <= 2) {
            const float y = ImGui::GetCursorScreenPos().y + Px(kUnderTitle);
            draw->AddRectFilled({from.x, y}, {from.x + room, y + 1}, color::kLine);
            ImGui::Dummy({0, Px(kUnderTitle) + 1});
        }
        break;
    case MarkBlock::Kind::Item:
    case MarkBlock::Kind::Paragraph: {
        const float line = ReadingLine(look.text), center = from.y + line / 2;
        const bool isBullet = block.marker == "-" || block.marker == "*" || block.marker == "+" || block.marker == "\xE2\x80\xA2";
        if (isItem && block.ticked >= 0) {
            const float half = Px(6), x = from.x - Px(12);
            draw->AddRect({x - half, center - half}, {x + half, center + half}, color::kFaint, Px(2));
            if (block.ticked) draw->AddText(GetFonts().body, TextPx(metric::kTinyText), {x - Px(6), center - TextPx(metric::kTinyText) / 2 - Px(1)}, color::kText, icon::kCheck);
        } else if (isItem && isBullet) {
            if (block.depth > 1) draw->AddCircle({from.x - Px(10), center}, Px(2.5f), color::kMuted);
            else draw->AddCircleFilled({from.x - Px(10), center}, Px(2.5f), color::kMuted);
        } else if (isItem && !block.marker.empty()) {
            const float size = look.text / metric::kText * ImGui::GetFontSize(), markerWidth = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0, block.marker.c_str()).x;
            draw->AddText(ImGui::GetFont(), size, {from.x - markerWidth - Px(5), from.y + ImFloor((line - size) / 2)}, color::kMuted, block.marker.c_str());
        }
        text(look.text, block.quotes ? color::kMuted : color::kText, false, room);
        break;
    }
    case MarkBlock::Kind::Code: {
        DrawCode(page, "##code", {.lines = &block.lines, .tokens = &block.tokens}, room);
        const ImVec2 to = ImGui::GetItemRectMax();
        std::string whole;
        if (ImGui::IsMouseHoveringRect(from, to))
            for (const std::string& line : block.lines) whole += line + "\n";
        CopyCorner("##copy", from, to, whole);
        break;
    }
    case MarkBlock::Kind::Table: DrawTable(page, look, block, room, state, link); break;
    case MarkBlock::Kind::Rule:
        draw->AddRectFilled({from.x, from.y + Px(4)}, {from.x + room, from.y + Px(4) + 1}, color::kLine);
        ImGui::Dummy({0, Px(8)});
        break;
    case MarkBlock::Kind::Details: {
        const float line = ReadingLine(look.text);
        std::string name;
        for (const MarkSpan& span : block.text) name += span.text;
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##details", {room, line}) && state) state->isOpen = !state->isOpen;
        NameItem(name);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        draw->AddText({from.x, from.y + ImFloor((line - ImGui::GetFontSize()) / 2)}, color::kMuted, state && state->isOpen ? icon::kChevronDown : icon::kChevronRight);
        ImGui::SetCursorScreenPos({from.x + Px(metric::kTwistie), from.y});
        text(look.text, color::kText, false, room - Px(metric::kTwistie));
        break;
    }
    }
    const float bottom = ImGui::GetCursorScreenPos().y;
    for (int q = 0; q < block.quotes; ++q) {
        const float x = from.x - indent + Px(look.quoteIndent) * static_cast<float>(q);
        draw->AddRectFilled({x, look.joinsQuotes && before && before->quotes > q ? above : from.y}, {x + Px(3), bottom}, color::kLine);
    }
    return link;
}

std::string DrawMarkdown(TextPage& page, const std::vector<MarkBlock>& blocks, float width) {
    static const MarkLook look;
    std::string pressed;
    const float left = ImGui::GetCursorPosX();
    for (size_t i = 0; i < blocks.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetCursorPosX(left);
        if (std::string link = DrawMarkBlock(page, look, i ? &blocks[i - 1] : nullptr, blocks[i], width); !link.empty()) pressed = std::move(link);
        ImGui::PopID();
    }
    return pressed;
}

} // namespace next
