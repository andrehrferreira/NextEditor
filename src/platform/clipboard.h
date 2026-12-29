#pragma once
#include <filesystem>
#include <memory>
#include <vector>

namespace next {

/// Files that were copied in the Explorer of Windows.
std::vector<std::filesystem::path> ClipboardFiles();
/// A picture that was copied, as the bytes of a PNG or BMP file. Empty when there is none.
std::vector<unsigned char> ClipboardPicture();

/// A picture in the two ways that other programs take one, in memory that Windows can have.
class PictureToCopy {
public:
    PictureToCopy() = default;
    /// `rgba` has rows without space between them, and `png` is the same picture as a file, empty to give it only as a bitmap.
    /// It takes long for a large one, so it is for another thread than the one of the window.
    PictureToCopy(const std::vector<unsigned char>& rgba, int width, int height, const std::vector<unsigned char>& png);

    bool IsEmpty() const { return !m_bitmap; }
    /// Gives it to the clipboard, once. `window` is the HWND that has it then. False while another program holds the
    /// clipboard, and it can be tried again. It waits for the program that copied before, for as long as that one hangs, so it
    /// is for another thread than the one of the window too.
    bool Give(void* window);

private:
    struct Free {
        void operator()(void* memory) const;
    };
    using Memory = std::unique_ptr<void, Free>;
    Memory m_bitmap;
    Memory m_png;
};

/// For the checks: pictures that are copied stay in this program, and what the person copied is neither read nor lost.
void KeepClipboardApart();

} // namespace next
