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

std::vector<std::filesystem::path> FindSignFonts(Signs signs) {
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<std::filesystem::path> files;
    if (signs == Signs::Usual) files = {L"seguisym.ttf", L"seguiemj.ttf", L"segoeui.ttf"};
    else if (signs == Signs::Asia) files = {L"YuGothM.ttc", L"msgothic.ttc", L"msyh.ttc", L"malgun.ttf"};
    else files = {L"malgun.ttf"};
    for (std::filesystem::path& file : files) file = std::filesystem::path(windows) / "Fonts" / file;
    return files;
}

std::span<const unsigned char> MapForever(const std::filesystem::path& file) {
    const HANDLE opened = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (opened == INVALID_HANDLE_VALUE) return {};
    const DWORD size = GetFileSize(opened, nullptr);
    const HANDLE mapping = CreateFileMappingW(opened, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(opened);
    if (!mapping) return {};
    const void* bytes = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (!bytes) return {};
    return {static_cast<const unsigned char*>(bytes), size};
}

} // namespace next
