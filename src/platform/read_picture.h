#pragma once
#include "platform/ico.h"
#include <memory>
#include <string>
#include <vector>

namespace next {

/// A picture as its file has it.
struct PictureRead {
    /// Its own size. The pixels are fewer when a side is longer than a card can hold, and more for a drawing.
    int width = 0;
    int height = 0;
    Pixels pixels;
    bool isTransparent = false;
    /// It is made of lines and not of pixels, as an .svg is.
    bool isDrawing = false;
    /// What is missing in what is shown, empty for nothing.
    std::string note;
    /// Why there is no picture, and more about it. Empty when there is one.
    std::string problem;
    std::string detail;
    /// More than 1 for a GIF or WebP that moves.
    int moments = 1;
};

/// Reads the bytes of a file with what Windows knows: PNG, JPEG, GIF, BMP, ICO, TIFF, WebP and SVG. What is in the bytes
/// decides, and not the name. It takes long for a large one, so it is for another thread than the one of the window.
/// `moment` is which picture of one that moves, from 0.
PictureRead ReadPicture(const std::vector<unsigned char>& file, int moment = 0);

/// A GIF or WebP that moves, one picture after the other and round again. All of it belongs to the thread that opens it.
class PictureReel {
public:
    /// The bytes have to stay as long as this lives.
    explicit PictureReel(const std::vector<unsigned char>& file);
    ~PictureReel();
    PictureReel(const PictureReel&) = delete;
    PictureReel& operator=(const PictureReel&) = delete;

    /// Goes to the next picture, and at first to the first one. What cannot be read ends the round there. False when nothing can.
    bool Next();
    /// The picture of now, whole, as rows of RGBA.
    const std::vector<unsigned char>& Rgba() const;
    int Width() const;
    int Height() const;
    /// Which one it is, from 0, and how many there are.
    int Moment() const;
    int Count() const;
    /// How long it stays.
    int Milliseconds() const;

private:
    struct State;
    std::unique_ptr<State> m_state;
};
/// Something can be seen through it.
bool IsTransparent(const std::vector<unsigned char>& rgba);
/// The file of a PNG with these pixels. Empty when Windows cannot make one.
std::vector<unsigned char> PngOf(const Pixels& pixels);

} // namespace next
