#include "picture_probe.h"
#include "platform/clipboard.h"
#include "platform/files.h"
#include "platform/read_picture.h"

using namespace next;

namespace {

Json Given(const std::optional<FilesToPaste>& taken) {
    if (!taken) return nullptr;
    Json files = Json::array();
    for (const std::filesystem::path& file : taken->files) files.push_back(PathText(file));
    return {{"files", files}, {"cut", taken->isCut}};
}

} // namespace

/// Each reading is a connection of its own to the screen, as that of another program.
Json Copy(const std::vector<unsigned char>& file) {
    const PictureRead read = ReadPicture(file);
    PictureToCopy picture(read.pixels.rgba, read.pixels.width, read.pixels.height, {});
    Json answer;
    unsigned long version = ClipboardVersion();
    const auto isAnother = [&] { return std::exchange(version, ClipboardVersion()) != version; };
    answer["given"] = picture.Give(nullptr) && picture.IsEmpty() && isAnother();
    answer["back"] = ReadPicture(ClipboardPicture()).pixels.rgba == read.pixels.rgba;
    answer["twice"] = ReadPicture(ClipboardPicture()).pixels.rgba == read.pixels.rgba;
    const std::vector<std::filesystem::path> files{PathFrom("/tmp/with space/100% ação.txt"), "/tmp/b"};
    answer["copies"] = GiveFiles(files, false, nullptr) && isAnother();
    answer["copied"] = {Given(TakeFiles()), Given(TakeFiles())};
    answer["cuts"] = GiveFiles(files, true, nullptr);
    answer["cut"] = {Given(TakeFiles()), Given(TakeFiles())};
    answer["noPicture"] = ClipboardPicture().empty();
    return answer;
}

Json Hung(const std::vector<unsigned char>&, int) { return Json(); }
