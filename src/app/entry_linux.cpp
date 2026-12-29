#include "app/entry.h"
#include "platform/places.h"
#include "platform/process.h"
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

namespace next {
namespace {

/// The desktop gives what it starts no output, or the one of its log, which nobody watches.
bool IsRead() {
    if (isatty(STDOUT_FILENO)) return true;
    struct stat out{};
    if (fstat(STDOUT_FILENO, &out) != 0 || S_ISCHR(out.st_mode)) return false;
    return Variable("JOURNAL_STREAM") != std::to_string(out.st_dev) + ":" + std::to_string(out.st_ino);
}

} // namespace

const SystemWords kSystemWords = {
    .refused = "It did not work: ",
    .registered = "The menu of applications has NextEditor now, and new terminals have the command \"next\"",
    .unregistered = "The menu of applications no longer has NextEditor, and the command \"next\" is gone",
    .noMenu = "the folder of applications is not known",
    .sessionEnds = "The session ends",
    .graphics = "OpenGL 3.3 is required.",
    .bin = "the Trash",
    .moveToBin = "Move to Trash",
    .reveal = "Open in File Manager",
    .agentLimit = "",
};

bool Print(const std::string& text) {
    std::printf("%s\n", text.c_str());
    std::fflush(stdout);
    return IsRead();
}

/// In the log of the desktop too, and in a window of zenity when there is one.
void ShowMessage(const std::string& text, bool isProblem) {
    std::fprintf(stderr, "%s\n", text.c_str());
    if (const std::filesystem::path zenity = FindInPath("zenity"); !zenity.empty())
        RunProgram(zenity, {isProblem ? "--error" : "--info", "--no-markup", "--title=NextEditor", "--text=" + text}, {});
}

} // namespace next

int main(int count, char** values) { return next::RunEditor({values + 1, values + count}); }
