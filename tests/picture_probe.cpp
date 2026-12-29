// Runs what reads and copies pictures, without a window of the editor, for test_pictures.py. Answers with one JSON, where the
// pixels are the rows of RGBA as hexadecimal numbers.
//   picture_probe read FILE N   the picture N of the file: its size, how many it has, its pixels and what is wrong with it
//   picture_probe play FILE N   what the file shows at each of N steps: which picture, how long, its pixels
//   picture_probe copy FILE     what comes back from the clipboard, given as a PNG with a bitmap and only as a bitmap, and the formats there
//   picture_probe hung FILE N   a copy as the editor does it, on another thread than the one of the window, while who copied before does not answer for N milliseconds
#include "picture_probe.h"
#include "platform/read_picture.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>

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

Json Play(const std::vector<unsigned char>& file, int steps) {
    Json shown = Json::array();
    PictureReel reel(file);
    for (int i = 0; i < steps && reel.Next(); ++i) shown.push_back({reel.Moment(), reel.Milliseconds(), RowsOf(reel.Rgba(), reel.Width())});
    return {{"count", reel.Count()}, {"shown", shown}};
}

} // namespace

Json ReadOne(const std::vector<unsigned char>& file, int moment) {
    const PictureRead read = ReadPicture(file, moment);
    return {{"size", {read.width, read.height}}, {"moments", read.moments}, {"transparent", read.isTransparent}, {"problem", read.problem}, {"rows", RowsOf(read.pixels.rgba, read.pixels.width)}};
}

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
