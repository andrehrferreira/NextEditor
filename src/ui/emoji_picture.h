#pragma once
#include <optional>
#include <vector>

namespace next {

/// An emoji as it is drawn, with four bytes for each pixel: red, green, blue and how much it covers.
struct EmojiPicture {
    /// The first pixel, from where the letter starts on its line.
    int left = 0, top = 0;
    int width = 0, height = 0;
    std::vector<unsigned char> pixels;
    /// Not for a sign that the font has only as a shape: it takes the colour of the text.
    bool hasColour = false;
};

/// Opens the font of the system with the emoji at the first call. Returns if there is one.
bool OpenEmoji();
/// The number of the letter in that font, 0 when it has none.
int IndexOfEmoji(char32_t letter);
/// How far the next letter is, for letters of this size.
std::optional<float> AdvanceOfEmoji(int index, float size);
/// Without pixels when there is nothing to see.
EmojiPicture DrawEmoji(int index, float size);

} // namespace next
