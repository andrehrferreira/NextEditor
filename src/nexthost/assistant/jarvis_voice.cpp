#include "nexthost/assistant/jarvis.h"
#include "nexthost/assistant/project_names.h"
#include "nexthost/assistant/words.h"
#include <algorithm>

/// What the voice heard. Nothing else comes in here: no operation of the host leads to it, so neither a model nor a page can speak for the
/// person. What approves something has to be surely heard, after the thing was whole on the screen, and never while the voice speaks.
namespace next {
namespace {

using Kind = SpokenWord::Kind;

/// Seconds that something has to be on the screen before the person begins to answer it.
constexpr double kToRead = 0.7;
constexpr size_t kLongestName = 80; // bytes

bool IsTaken(Kind kind) { return kind == Kind::Cancel || kind == Kind::Stop || kind == Kind::Mute; }

} // namespace

void Jarvis::Speak(HostBase& host, const Phrase& phrase) { m_voice.Say(host, SpeaksPortuguese(host) ? phrase.portuguese : phrase.english); }

void Jarvis::Reply(HostBase& host, const Phrase& phrase) {
    m_talk.AddLine("assistant", phrase.english);
    Speak(host, phrase);
}

bool Jarvis::WasSeen(const HostBase& host, double since, const Voice::Heard& heard) const {
    return m_isShown && m_bar && !host.IsScreenTaken() && since && heard.beganAt >= std::max(since, m_shownSince) + kToRead;
}

void Jarvis::Hear(HostBase& host, const Voice::Heard& heard) {
    if (PlainWords(heard.text).empty()) return;
    ShowNews(host);
    // Words out of the loudspeaker can be those of the model. The three that only end something count, and nothing else.
    if (heard.isOverSpeech && !IsTaken(HeardWordOf(heard.text).kind)) return m_talk.AddLine("assistant", "I heard something while I was speaking, and it does not count. Say it again.");
    m_questions.problem.clear(), m_orders.problem.clear(), m_talk.problem.clear();
    if (const std::optional<Phrase> answer = HearApproval(host, heard)) {
        m_talk.AddLine("you", heard.text);
        if (!answer->IsEmpty()) Reply(host, *answer);
        return;
    }
    if (DoWord(host, heard.text, true)) return;
    try {
        m_talk.Hear(heard.text, heard.confidence);
    } catch (const std::runtime_error& wrong) {
        m_talk.problem = wrong.what();
    }
}

std::optional<Phrase> Jarvis::HearApproval(HostBase& host, const Voice::Heard& heard) {
    const SpokenWord word = HeardWordOf(heard.text);
    const OpenQuestion* question = m_questions.First();
    if (!question || question->Id() != m_marked.question) m_marked = {};
    if (word.kind == Kind::Confirm) return HearConfirm(host, heard, word.rest);
    if (word.kind == Kind::Allow) return HearAllow(host, heard, word.rest);
    if (!question) {
        if (word.kind != Kind::Choose || PlainWords(heard.text).find(' ') == std::string::npos) return std::nullopt; // a number alone can answer the assistant
        return Both("There is no question on the bar.", "Não há pergunta na barra.");
    }
    size_t choice = word.kind == Kind::Choose ? static_cast<size_t>(word.rest.front() - '1') : question->asked.choices.size();
    if (word.kind != Kind::Choose) {
        const std::string plain = PlainWords(heard.text);
        choice = static_cast<size_t>(std::ranges::find(question->asked.choices, plain, [](const std::string& each) { return PlainWords(each); }) - question->asked.choices.begin());
        if (choice == question->asked.choices.size()) return std::nullopt;
    }
    if (Phrase wrong = WhyNotByVoice(host, heard, *question); !wrong.IsEmpty()) return wrong;
    if (choice >= question->asked.choices.size()) return Both("That question has no such choice.", "Essa pergunta não tem essa opção.");
    m_marked = {question->Id(), static_cast<int>(choice)};
    return Both("{0}: {1}. To answer that, say \"confirm {0}\".", "{0}: {1}. Para responder isso, diga: confirma {0}.", question->project, question->asked.choices[choice]);
}

Phrase Jarvis::WhyNotByVoice(const HostBase& host, const Voice::Heard& heard, const OpenQuestion& question) const {
    const std::string& kind = question.asked.kind;
    if (question.asked.isRisky || (kind != "choice" && kind != "permission")) return Both("That needs your click on the bar or in the window of {}.", "Isso precisa do seu clique na barra ou na janela de {}.", question.project);
    if (heard.confidence < kSureHeard) return Both("I am not sure what I heard. Say it again.", "Não ouvi direito. Repita, por favor.");
    if (!WasSeen(host, m_questions.Since(), heard)) return Both("That question came just now. Read it and say that again.", "Essa pergunta acabou de chegar. Leia e repita.");
    return {};
}

std::optional<Phrase> Jarvis::HearAllow(HostBase& host, const Voice::Heard& heard, const std::string& name) {
    const OpenQuestion* question = m_questions.First();
    if (!question || question->asked.kind == "choice" || !IsNameOf(name, question->project)) {
        if (!IsProject(host, name)) return std::nullopt;
        return Both("No permission for {} is asked on the bar.", "Não há pedido de permissão de {} na barra.", name);
    }
    if (Phrase wrong = WhyNotByVoice(host, heard, *question); !wrong.IsEmpty()) return wrong;
    const std::string project = question->project;
    m_questions.Answer(host, question->Id(), 0); // the first one is the yes of a permission
    return Both("Allowed for {}.", "Permitido para {}.", project);
}

std::optional<Phrase> Jarvis::HearConfirm(HostBase& host, const Voice::Heard& heard, const std::string& name) {
    const SpokenOrder* order = m_orders.First();
    const OpenQuestion* question = m_marked.question.empty() ? nullptr : m_questions.First();
    if (name.empty()) {
        if (!order && !question) return Both("No order waits.", "Nenhuma ordem espera.");
        return Both("Say \"confirm {0}\", or press the button.", "Diga: confirma {0}, ou aperte o botão.", order ? order->project : question->project);
    }
    // A name that is always misheard would never confirm. With one order, which the person has before their eyes, it can mean no other.
    const bool isOfOrder = order && (IsNameOf(name, order->project) || (m_orders.Count() == 1 && IsOnlyAlike(host, name, order->project)));
    const bool isOfQuestion = question && (IsNameOf(name, question->project) || (isOfOrder && question->project == order->project));
    if (isOfOrder && isOfQuestion) return Both("{} has an order and an answer that wait. Press the one that you mean.", "{} tem uma ordem e uma resposta esperando. Aperte a que você quer.", order->project);
    if (!isOfOrder && !isOfQuestion) {
        // Of two orders, or of two projects that sound like it, nobody knows which one was meant.
        if (order && SoundDistance(name, order->project) >= 0) return Both("I heard \"{0}\". Say \"confirm {1}\" again, or press Send.", "Ouvi {0}. Repita: confirma {1}, ou aperte enviar.", name, order->project);
        if (IsProject(host, name)) return Both("No order for {} is on the bar.", "Não há ordem para {} na barra.", name);
        return std::nullopt; // a sentence, such as "confirm that the tests pass"
    }
    if (isOfQuestion) {
        if (Phrase wrong = WhyNotByVoice(host, heard, *question); !wrong.IsEmpty()) return wrong;
        const std::string project = question->project;
        const Marked marked = std::exchange(m_marked, {});
        m_questions.Answer(host, marked.question, marked.choice);
        return Both("Answered to {}.", "Respondido para {}.", project);
    }
    if (heard.confidence < kSureHeard) return Both("I am not sure what I heard. Say it again.", "Não ouvi direito. Repita, por favor.");
    if (!order->shownAt) return Both("The order is not whole on the screen. Read it on the bar and press Send.", "A ordem não está inteira na tela. Leia na barra e aperte enviar.");
    if (!WasSeen(host, order->shownAt, heard)) return Both("That order came just now. Read it and say that again.", "Essa ordem acabou de chegar. Leia e repita.");
    m_orders.Confirm(host, order->id, true);
    return Phrase(); // the line that it was sent comes when its window took it
}

bool Jarvis::IsOnlyAlike(const HostBase& host, const std::string& name, const std::string& project) const {
    return name.size() <= kLongestName && IsNearlyNameOf(name, project) &&
           std::ranges::none_of(host.Windows(), [&](const HostWindow& window) { return window.project != project && SoundDistance(name, window.project) >= 0; });
}

bool Jarvis::IsProject(const HostBase& host, const std::string& name) const {
    return name.size() <= kLongestName && std::ranges::any_of(host.Windows(), [&](const HostWindow& window) { return IsNameOf(name, window.project); });
}

} // namespace next
