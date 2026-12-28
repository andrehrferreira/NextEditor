#include "platform/fonts.h"
#include <windows.h>

namespace next {

FontFile FindFont(Face face) {
    constexpr float kSegoe = 1.33f, kOne = 1; // ascent and descent in the file of each face
    struct Known {
        const char* file;
        float line;
    };
    constexpr Known kKnown[] = {{"segoeui.ttf", kSegoe}, {"bahnschrift.ttf", kOne}, {"seguisb.ttf", kSegoe}, {"consola.ttf", kOne}, {"segoeuii.ttf", kSegoe}, {"seguisbi.ttf", kSegoe}}; // in the order of Face
    const Known& known = kKnown[static_cast<int>(face)];
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    return {std::filesystem::path(windows) / "Fonts" / known.file, known.line};
}

} // namespace next
