#pragma once
#include "agent/conversation.h"
#include "agent/text_page.h"
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;

/// The question of Claude Code in the place of the box where messages are written: may it do this, is the plan good, or
/// something that it wants to know.
class QuestionBox {
public:
    /// Draws the first question that waits. Nothing is drawn when there is none.
    /// `hasKeys` is if the keyboard is in the panel, so that its keys answer.
    /// With `more` it is the one of an agent of the editor, over the field of the conversation that started it: only the mouse
    /// answers, as the keys write the message. `more` is how many other questions wait behind it.
    void Draw(App& app, Conversation& tab, float width, bool hasKeys, std::optional<size_t> more = {});
    /// The choices of now, for the checks.
    std::string State() const;

private:
    struct Choice {
        enum class Kind { Yes, No, Tell };
        Kind kind = Kind::Yes;
        std::string text;
        /// What is allowed from now on with this answer.
        Json rules;
    };
    /// Reads the question again when it is another one.
    void Prepare(const App& app, const Conversation& tab);
    /// Two agents can number their questions in the same way.
    static std::string KeyOf(const Conversation& tab);
    /// A press that was on its way to something else does not answer a question that appeared under the mouse.
    bool IsTooSoon() const;
    void DrawAsker(const std::string& name, size_t more, float width);
    void DrawTitle(App& app, const Conversation& tab, float width);
    void DrawDetail(float width);
    /// Rows with a number, chosen by mouse, number or arrows. Returns the one that was pressed, or -1.
    int DrawChoices(Question& question, float width);
    bool DrawTell(Question& question, int number, float width);
    void DrawPermission(App& app, Conversation& tab, float width);

    /// The question with options, which can have more than one part.
    void DrawAsked(Conversation& tab, float width);
    void DrawParts(Question& question, const Json& parts);
    /// Returns if the part is answered now.
    bool DrawOptions(Question& question, const Json& part, float width);
    /// The number of the option whose preview is shown: the one of the keyboard and the mouse, else the chosen one, else the
    /// first that has one. -1 when no option has one.
    int PreviewOf(const Question& question, const Json& part) const;
    /// The text that comes with an option, such as the message that would be sent. `least` and `most` are of its height.
    void DrawPreview(const Question& question, const Json& part, float width, float least, float most);
    static bool IsAnswered(const Question& question, size_t part);
    static Json AnswerOf(const Question& question, const Json& parts);

    std::string m_shown;
    double m_since = 0;
    bool m_hasKeys = false;
    bool m_isOnField = false;
    /// The agent of the editor that asks, over the field of another conversation. Empty for a question of the conversation itself.
    std::string m_asker;
    size_t m_more = 0;

    std::string m_title;
    std::string m_link;
    std::string m_folder;
    std::string m_detail;
    std::string m_warning;
    std::vector<DiffLine> m_diff;
    std::vector<std::string> m_lines;
    std::vector<std::vector<Token>> m_tokens;
    std::vector<Choice> m_choices;
    TextPage m_page;
    /// Height of what it is about, which is known after the first frame.
    float m_detailHeight = 0;

    /// The option where the mouse came to rest, or -1. One that it only passes on its way to the preview does not count.
    int m_restsOn = -1;
    /// A mouse that lay there before the question came points at nothing.
    bool m_hasMoved = false;
    /// The person marks text in the preview, so the field does not take the keyboard back.
    bool m_isReading = false;
    /// The part and the option that are shown, and the room that the longest preview of the part takes in this width.
    size_t m_previewPart = 0;
    int m_previewShown = -1;
    float m_previewWidth = 0;
    float m_previewHeight = 0;
    /// For the checks.
    std::string m_previewState;
};

} // namespace next
