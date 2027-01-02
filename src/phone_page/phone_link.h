#pragma once
#include "phone_page/qr_code.h"
#include "platform/json_text.h"
#include <memory>
#include <string>

namespace next {

class App;

/// The window of the command "Phone: Connect": the page for the phone is turned on here, Tailscale gives it to the devices of the
/// person, and a code and a yes connect each of them. The host does all of it. See docs/specs/phone.md.
class PhoneLink {
public:
    void Show() { m_opens = true; }
    static void TurnOn();
    /// Over the window, in every frame.
    void Draw(App& app);
    /// If this is the number of the last press. It is used up then.
    bool TakePress(const std::string& number);
    /// Steps stand for the person and their accounts are at stake, so nothing is pressed.
    bool isDriven = false;

private:
    /// What the host said. The window may be closed by then.
    struct Said {
        /// Null until the first answer.
        Json state;
        bool isLooking = false;
        std::string press;
        bool isWaiting = false;
        std::string problem;
    };

    bool MayPress() const;
    void Look(App& app);
    /// Asks the host for something that only a press of the person does.
    void Press(App& app, const char* method, Json parameters);
    void DrawOff();
    void DrawAddress(App& app, const Json& net);
    void DrawCode(App& app, const std::string& address, bool isShared);
    void DrawAsks(App& app, const Json& asks);
    void DrawDevices(App& app, const Json& devices);

    std::shared_ptr<Said> m_said = std::make_shared<Said>();
    bool m_opens = false;
    double m_nextLook = 0;
    /// The picture of the text that it was made from.
    QrCode m_picture;
    std::string m_pictured;
};

} // namespace next
