#pragma once
#include <filesystem>

namespace next {

/// The faces of the editor, named by what each one is for.
enum class Face { Text, Narrow, Bold, Mono, Italic, BoldItalic };

struct FontFile {
    /// Empty when the computer has none for the face.
    std::filesystem::path path;
    /// What the face takes above and below the line of the letters, for a letter of 1.
    float line = 1;
};

/// The file of the system that each face is read from.
FontFile FindFont(Face face);

} // namespace next
