// Runs what reads and copies pictures, without a window of the editor, for test_pictures.py. Answers with one JSON, where the
// pixels are the rows of RGBA as hexadecimal numbers.
//   picture_probe read FILE N   the picture N of the file: its size, how many it has, its pixels and what is wrong with it
//   picture_probe play FILE N   what the file shows at each of N steps: which picture, how long, its pixels
//   picture_probe copy FILE     what comes back from the clipboard, given as a PNG with a bitmap and only as a bitmap, and the formats there
//   picture_probe hung FILE N   a copy as the editor does it, on another thread than the one of the window, while who copied before does not answer for N milliseconds
#include "platform/clipboard.h"
#include "platform/json_text.h"
#include "platform/read_picture.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <windows.h>

using namespace next;

namespace {

Json RowsOf(const std::vector<unsigned char>& rgba, int width) {
    Json rows = Json::array();
    const size_t row = static_cast<size_t>(width) * 4;
    for (size_t at = 0; row && at < rgba.size(); at += row) {
        std::string text;
        for (size_t i = 0; i < row; ++i) text += std::format("{:02x}", rgba[at + i]);
        rows.push_back(text);
    }
    return rows;
}

Json ReadOne(const std::vector<unsigned char>& file, int moment) {
    const PictureRead read = ReadPicture(file, moment);
    return {{"size", {read.width, read.height}}, {"moments", read.moments}, {"transparent", read.isTransparent}, {"problem", read.problem}, {"rows", RowsOf(read.pixels.rgba, read.pixels.width)}};
}

Json Play(const std::vector<unsigned char>& file, int steps) {
    Json shown = Json::array();
    PictureReel reel(file);
    for (int i = 0; i < steps && reel.Next(); ++i) shown.push_back({reel.Moment(), reel.Milliseconds(), RowsOf(reel.Rgba(), reel.Width())});
    return {{"count", reel.Count()}, {"shown", shown}};
}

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

} // namespace

int main(int count, char** given) {
    if (count < 3) return EXIT_FAILURE;
    const std::string what = given[1];
    std::ifstream stream(std::filesystem::path(given[2]), std::ios::binary);
    const std::vector<unsigned char> file{std::istreambuf_iterator<char>(stream), {}};
    const int number = count > 3 ? std::atoi(given[3]) : 0;
    const Json answer = what == "read" ? ReadOne(file, number) : what == "play" ? Play(file, number) : what == "copy" ? Copy(file) : what == "hung" ? Hung(file, number) : Json();
    std::puts(answer.dump().c_str());
    return answer.is_null() ? EXIT_FAILURE : EXIT_SUCCESS;
}
