#include "picture_probe.h"
#include "platform/clipboard.h"
#include "platform/read_picture.h"
#include <format>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <windows.h>

using namespace next;

namespace {

/// A clipboard of its own, which Windows gives to each station of windows, so what the person copied stays. Says why there is none.
std::string UseOwnStation(HDESK& desktop) {
    const HWINSTA station = CreateWindowStationW(nullptr, 0, GENERIC_ALL, nullptr);
    if (!station || !SetProcessWindowStation(station)) return "no station";
    wchar_t name[256] = {};
    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, name, sizeof name, nullptr) || std::wstring_view(name) == L"WinSta0") return "the station of the person";
    desktop = CreateDesktopW(L"Default", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    return desktop && SetThreadDesktop(desktop) ? "" : std::format("no desktop, {}", GetLastError());
}

HWND NewWindow() { return CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr); }

} // namespace

Json Hung(const std::vector<unsigned char>& file, int milliseconds) {
    HDESK desktop = nullptr;
    if (const std::string problem = UseOwnStation(desktop); !problem.empty()) return {{"error", problem}};
    std::promise<bool> isThere;
    std::thread other([&] {
        SetThreadDesktop(desktop);
        const bool owns = OpenClipboard(NewWindow()) && EmptyClipboard();
        SetClipboardData(CF_DIB, nullptr); // it says that it has a picture, and makes it only when somebody asks
        CloseClipboard();
        isThere.set_value(owns);
        Sleep(static_cast<DWORD>(milliseconds));
    });
    Json answer{{"owned", isThere.get_future().get()}};
    const PictureRead read = ReadPicture(file);
    PictureToCopy picture(read.pixels.rgba, read.pixels.width, read.pixels.height, {});
    const HWND window = NewWindow();
    std::thread([&] { SetThreadDesktop(desktop), answer["given"] = picture.Give(window); }).join();
    other.join();
    answer["copied"] = ReadOne(ClipboardPicture(), 0);
    return answer;
}

Json Copy(const std::vector<unsigned char>& file) {
    HDESK desktop = nullptr;
    if (const std::string problem = UseOwnStation(desktop); !problem.empty()) return {{"error", problem}};
    const HWND window = NewWindow();
    const PictureRead read = ReadPicture(file);
    Json answer{{"window", window != nullptr}};
    for (const bool hasPng : {true, false}) {
        PictureToCopy picture(read.pixels.rgba, read.pixels.width, read.pixels.height, hasPng ? PngOf(read.pixels) : std::vector<unsigned char>());
        const bool isGiven = picture.Give(window);
        Json one = ReadOne(ClipboardPicture(), 0);
        one["given"] = isGiven, one["bitmap"] = IsClipboardFormatAvailable(CF_BITMAP) != 0, one["dib"] = IsClipboardFormatAvailable(CF_DIB) != 0;
        answer[hasPng ? "png" : "bmp"] = std::move(one);
    }
    // Another program holds the clipboard: it is not lost, and it can be tried again.
    PictureToCopy later(read.pixels.rgba, read.pixels.width, read.pixels.height, {});
    OpenClipboard(NewWindow());
    answer["held"] = !later.Give(window) && !later.IsEmpty();
    CloseClipboard();
    answer["again"] = later.Give(window);
    return answer;
}
