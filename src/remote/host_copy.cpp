#include "remote/host_copy.h"
#include "nexthost/places.h"
#include "platform/process.h"
#include <format>
#include <string>
#include <windows.h>

namespace next {

std::filesystem::path CopyOfHost(const std::filesystem::path& store) {
    namespace fs = std::filesystem;
    const fs::path from = OwnProgram().parent_path(), own = from / nexthost::kProgram;
    const std::string build = nexthost::BuildOf(own);
    if (build.empty()) return {};
    std::error_code failed;
    const fs::path to = fs::absolute(store) / nexthost::kFolder / build, defaults = to / nexthost::kDefaults;
    fs::path program = to / nexthost::kProgram;
    // Without them only the network of a team or the voice does not work, so nothing waits for them. They come before the host, which
    // starts them from there.
    for (const char* name : {nexthost::kLinkProgram, nexthost::kVoiceProgram}) {
        const fs::path copy = to / name, here = from / name;
        if (!fs::exists(here, failed) || fs::exists(copy, failed)) continue;
        fs::create_directories(to, failed);
        const fs::path part = to / std::format("unfinished-{}-{}-{}", GetCurrentProcessId(), GetCurrentThreadId(), name);
        if (CopyFileW(here.c_str(), part.c_str(), FALSE)) fs::rename(part, copy, failed);
        fs::remove(part, failed);
    }
    if (fs::exists(program, failed)) return program;
    fs::create_directories(defaults.parent_path(), failed);
    fs::copy_file(from / nexthost::kDefaults, defaults, fs::copy_options::overwrite_existing, failed);
    if (failed && !fs::exists(defaults, failed)) return {};
    // The program comes last, because a folder with it counts as whole. Windows keeps its time, which is the name of the build.
    const fs::path unfinished = to / std::format("unfinished-{}-{}.exe", GetCurrentProcessId(), GetCurrentThreadId());
    if (CopyFileW(own.c_str(), unfinished.c_str(), FALSE)) fs::rename(unfinished, program, failed);
    fs::remove(unfinished, failed); // there still when another window was first
    return fs::exists(program, failed) ? program : fs::path();
}

} // namespace next
