#pragma once
#include <filesystem>
#include <span>
#include <vector>

namespace next {

/// The faces of the editor, named by what each one is for.
enum class Face { Text, Narrow, Bold, Mono, Italic, BoldItalic };

struct FontFile {
    /// Empty when the computer has none for the face.
    std::filesystem::path path;
    /// What the face takes above and below the line of the letters, for a letter of 1.
    float line = 1;
    /// A file with the arrows and other signs that the face does not have. Empty when it has them, as on Windows.
    std::filesystem::path signs = {};
};

/// The file of the system that each face is read from.
FontFile FindFont(Face face);

/// Letters that the font of the terminal does not have.
enum class Signs { Usual, Asia, Korea };
/// Files of the system that can have them, in the order of choice. Some may not be there.
std::vector<std::filesystem::path> FindSignFonts(Signs signs);
/// Only on Linux: the font with the emoji in their colours. Empty when the computer has none.
std::filesystem::path FindEmojiFont();
/// The bytes of a file, of which only what is used is read. They stay until the program ends. Empty when it cannot be opened.
std::span<const unsigned char> MapForever(const std::filesystem::path& file);

} // namespace next
