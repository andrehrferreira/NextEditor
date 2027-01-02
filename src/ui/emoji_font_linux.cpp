#if !defined(_WIN32)

#include "ui/emoji_font.h"

namespace next {
namespace {

EmojiCount g_count;

} // namespace

void MergeEmoji(ImFont* /*face*/) {}

bool HasLetter(ImFont* face, ImWchar letter) {
    return face && face->GetFontBaked(face->LegacySize)->FindGlyphNoFallback(letter) != nullptr;
}

const EmojiCount& CountEmoji() { return g_count; }

} // namespace next

#endif
