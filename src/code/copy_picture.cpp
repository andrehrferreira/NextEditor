#include "code/copy_picture.h"
#include "app/app.h"
#include "platform/clipboard.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/read_picture.h"
#include <chrono>
#include <imgui.h>
#include <new>
#include <thread>

namespace next {
namespace {

/// Programs that look at each copy hold the clipboard for a moment.
constexpr std::chrono::milliseconds kPatience{1000}, kBetween{10};
/// Seconds until the person hears that it does not arrive. Windows waits for the program that copied before, also when it hangs.
constexpr double kLongest = 10;
constexpr double kDoneFor = 1.5;
constexpr const char* kIsHeld = "The picture was not copied: another program holds the clipboard";

PictureToCopy Prepare(const std::filesystem::path& file, int moment) {
    const std::string text = ReadFile(file);
    const std::vector<unsigned char> bytes(text.begin(), text.end());
    const PictureRead read = ReadPicture(bytes, moment);
    if (!read.problem.empty()) return {};
    // Many programs lose the transparency of a bitmap, and keep that of a PNG.
    const std::vector<unsigned char> png = text.starts_with("\x89PNG") ? bytes : read.isTransparent ? PngOf(read.pixels) : std::vector<unsigned char>();
    return {read.pixels.rgba, read.pixels.width, read.pixels.height, png};
}

/// Says what went wrong, nothing when it is in the clipboard.
std::string Copy(const std::filesystem::path& file, int moment, void* window) {
    try {
        PictureToCopy picture = Prepare(file, moment);
        if (picture.IsEmpty()) return "The picture was not copied: its file cannot be read any more, or there is not enough free memory";
        for (const auto giveUp = std::chrono::steady_clock::now() + kPatience; !picture.Give(window); std::this_thread::sleep_for(kBetween))
            if (std::chrono::steady_clock::now() >= giveUp) return kIsHeld;
        return "";
    } catch (const std::bad_alloc&) {
        return "The picture was not copied: there is not enough free memory";
    }
}

} // namespace

void CopyPicture::Start(App& app, const std::filesystem::path& file, int moment) {
    m_file = file, m_doneAt = -1, m_giveUp = ImGui::GetTime() + kLongest;
    m_copying.Start([file, moment, window = app.host.Window()] { return Copy(file, moment, window); });
}

void CopyPicture::Update(App& app) {
    if (const std::optional<std::string> problem = m_copying.Take()) {
        if (problem->empty()) m_doneAt = ImGui::GetTime(), ++m_count;
        else app.Notify(LogLevel::Warning, "Editor", *problem);
    } else if (m_copying.IsWorking() && ImGui::GetTime() >= m_giveUp) {
        m_copying.Drop();
        app.Notify(LogLevel::Warning, "Editor", kIsHeld);
    }
}

bool CopyPicture::IsDone(const std::filesystem::path& file) const { return m_doneAt >= 0 && ImGui::GetTime() < m_doneAt + kDoneFor && file == m_file; }

} // namespace next
