#pragma once
#include <chrono>
#include <filesystem>
#include <format>
#include <string>

/// What the host and the windows have to agree on. The files are in host/ of the folder of what the editor remembers.
namespace next::nexthost {

/// Grows only when a program of before could not understand one of now. A new field or operation does not change it.
inline constexpr int kProtocol = 1;
#ifdef _WIN32
inline constexpr const char* kProgram = "nexthost.exe";
/// Connects this computer with the others of a team. Not in every build.
inline constexpr const char* kLinkProgram = "nextlink.exe";
/// Hears and speaks for the assistant. Not in every build.
inline constexpr const char* kVoiceProgram = "nextvoice.exe";
#else
inline constexpr const char* kProgram = "nexthost";
/// Connects this computer with the others of a team. Not in every build.
inline constexpr const char* kLinkProgram = "nextlink";
/// Hears and speaks for the assistant. Not in every build.
inline constexpr const char* kVoiceProgram = "nextvoice";
#endif
inline constexpr const char* kFolder = "host";
/// There while a host runs, with its process and its build. A host that ends as it should takes it away, so one that is left
/// is of a host that fell.
inline constexpr const char* kRunning = "running.json";
/// What the windows know of the builds and the falls of the host. Only a window that has its FileTurn starts a host.
inline constexpr const char* kLife = "life.json";
/// The settings that the host reads, copied with it.
inline constexpr const char* kDefaults = "settings/editor-default.json";

/// Name of the build of a program, by the time of its file, which a copy keeps: "20261227-181203". A later one is greater.
inline std::string BuildOf(const std::filesystem::path& program) {
    std::error_code problem;
    const auto time = std::filesystem::last_write_time(program, problem);
    if (problem) return {};
    return std::format("{:%Y%m%d-%H%M%S}", std::chrono::floor<std::chrono::seconds>(std::filesystem::file_time_type::clock::to_sys(time)));
}

} // namespace next::nexthost
