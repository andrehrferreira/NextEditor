#pragma once
#include "app/editor.h"
#include "code/moving_picture.h"
#include "platform/later.h"
#include "platform/live_texture.h"
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <memory>
#include <string>

namespace next {

/// Where a picture is in its tab.
struct PicturePlace {
    /// Pixels of the screen for each one of the picture. 0 fits it in the tab.
    float zoom = 0;
    /// What is in the middle of the tab, from 0 to 1 of the picture.
    float x = 0.5f;
    float y = 0.5f;
};

/// A file of a picture. It is read outside of the window, again each time that it changes on the disk.
class PictureEditor : public Editor {
public:
    /// `path` is the one of the file, as in Document.
    explicit PictureEditor(std::string path);

    const char* Kind() const override { return "Picture"; }
    void BeginFrame(App& app, float seconds) override;
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string Status() const override;
    std::string State() const override;

    PicturePlace Keep() const { return m_place; }
    void Restore(PicturePlace place);
    /// The keys of the zoom are for the picture: the mouse is over it, and the person does not write somewhere else.
    bool TakesZoom() const;
    /// One step larger or smaller around the mouse. 0 fits it in the tab.
    void Zoom(int direction);

private:
    /// Looks for the picture after this one in its folder, or before it. The tab shows it when it is found.
    void Step(const App& app, bool goesOn);
    /// The tab shows this file from now on. The picture of before stays until the new one is read.
    void Turn(const std::string& path);
    void Copy(App& app) const;
    /// Goes on with one that moves, by the time since the frame before.
    void Play(float seconds);
    /// The one on the screen of a picture that moves, null for one that does not.
    std::shared_ptr<const MovingPicture::Moment> Moment() const { return m_shown.moving ? m_shown.moving->Now() : nullptr; }
    void HandleKeys(App& app);
    /// The buttons over the picture, while the mouse is in the tab.
    void DrawStrip(App& app);
    /// What is not shown of the file, empty for nothing.
    std::string Note() const;

    /// What a look at the file found.
    struct Look {
        /// False when the file is as before, and then there is nothing else here.
        bool isNew = false;
        std::string version;
        uintmax_t bytes = 0;
        int width = 0;
        int height = 0;
        bool isTransparent = false;
        bool isDrawing = false;
        std::string note;
        std::string problem;
        std::string detail;
        /// The first picture of one that moves.
        std::unique_ptr<LiveTexture> texture;
        int moments = 1;
        std::unique_ptr<MovingPicture> moving;
    };
    static Look LookAt(const std::filesystem::path& file, const std::string& known, const LiveTexture::Card& card);
    void Follow(App& app);
    void Take(Look look);

    void HandleMouse();
    void DrawPicture() const;
    /// The zoom at which all of it is seen, and never more than its own size.
    float Fit() const;
    float Shown() const { return m_place.zoom > 0 ? m_place.zoom : Fit(); }
    /// The place without empty room beside the picture.
    PicturePlace Settled() const;
    /// Changes the zoom, and what is under the mouse stays there.
    void ZoomTo(float zoom);
    void PressPicture();

    std::string m_path;
    Later<Look> m_looking;
    double m_nextLook = 0;
    /// The picture on the screen, or why there is none.
    Look m_shown;
    /// When the file could not be read for the first time, while the picture of before stays. -1 when it can.
    double m_failedAt = -1;
    /// The name of the next picture of the folder, or of the one before.
    Later<std::string> m_finding;
    /// The picture on the screen is still the one of the file of before.
    bool m_hasTurned = false;

    bool m_isPaused = false;
    /// Milliseconds that the picture of now was shown.
    float m_played = 0;

    PicturePlace m_place;
    /// Of the tab, in pixels of the screen.
    ImVec2 m_corner;
    ImVec2 m_room;
    float m_wheel = 0;
    bool m_isHeld = false;
    bool m_isDragged = false;
    bool m_isUnderMouse = false;
    bool m_hasKeys = false;
    bool m_wantsFocus = false;
    int m_lastActive = -10;
    int m_lastDrawn = -10;
    /// For the checks: how many versions of the file were shown, how often one that moves went on, how many pictures were copied
    /// in this window, and the longest frame in milliseconds, in all and of the processor.
    int m_versions = 0;
    int m_steps = 0;
    int m_copies = 0;
    float m_slowest = 0;
    float m_slowestWork = 0;
};

/// The name is one of a picture that the editor shows.
bool IsPicture(const std::string& path);
/// A drawing in text. It opens as a picture, and its text can be edited.
bool IsSvg(const std::string& path);

} // namespace next
