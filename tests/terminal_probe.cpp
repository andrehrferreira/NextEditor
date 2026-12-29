// The screen of a terminal without the editor, for test_terminal.py: it reads what the terminal of Windows sends, takes a new size
// where that is asked, and writes each line that it has.
//
// terminal_probe COLUMNS ROWS PLACE NEW_COLUMNS NEW_ROWS, with the text on its input. PLACE is how much of it came before the size was asked.
#include "terminal/terminal_screen.h"
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <io.h>
#include <iostream>
#include <iterator>
#include <string>

/// The only thing of Dear ImGui that the screen calls, without the time that it takes to build all of it.
int ImTextCharToUtf8(char out[5], unsigned int letter) {
    int size = 0;
    const auto add = [&](unsigned int byte) { out[size++] = static_cast<char>(byte); };
    if (letter < 0x80) add(letter);
    else if (letter < 0x800) add(0xC0 | letter >> 6);
    else if (letter < 0x10000) add(0xE0 | letter >> 12), add(0x80 | (letter >> 6 & 0x3F));
    else add(0xF0 | letter >> 18), add(0x80 | (letter >> 12 & 0x3F)), add(0x80 | (letter >> 6 & 0x3F));
    if (letter >= 0x80) add(0x80 | (letter & 0x3F));
    out[size] = 0;
    return size;
}

int main(int count, char** values) {
    if (count != 6) return 2;
    _setmode(_fileno(stdin), _O_BINARY);
    const std::string text(std::istreambuf_iterator<char>(std::cin), {});
    const size_t place = std::strtoull(values[3], nullptr, 10);
    next::TerminalScreen screen(std::atoi(values[1]), std::atoi(values[2]), 100000);
    screen.Write(std::string_view(text).substr(0, place));
    screen.ResizeAtRedraw(std::atoi(values[4]), std::atoi(values[5]));
    screen.Write(std::string_view(text).substr(place));
    screen.FinishResize();
    for (size_t row = 0; row < screen.Count(); ++row) std::printf("%s%s", screen.TextOf(row).c_str(), screen.Row(row).isWrapped ? "" : "\n");
}
