// The questions to the person. Each is a window of the extension, and only that window can answer it.
import {SAYS} from "./guard.js";

const LONGEST = 110; // seconds
const questions = new Map();

/// True when the person says yes. No, a closed window, no answer in time and Stop are a no.
export function askPerson(call, {kind, site, detail, isLasting}) {
    const id = crypto.randomUUID();
    return new Promise(done => {
        const question = {title: SAYS[kind], site, detail, isLasting, who: call.who, window: null, answer: null};
        const end = answer => {
            if (!questions.delete(id)) return;
            clearTimeout(timer);
            if (question.window) chrome.windows.remove(question.window).catch(() => {});
            done(answer);
        };
        const timer = setTimeout(() => end(false), LONGEST * 1000);
        question.answer = end;
        questions.set(id, question);
        call.signal.addEventListener("abort", () => end(false), {once: true});
        chrome.windows.create({url: `ask.html?${id}`, type: "popup", width: 460, height: 380, focused: true}).then(made => {
            question.window = made.id;
            if (!questions.has(id)) chrome.windows.remove(made.id).catch(() => {});
        }, () => end(false));
    });
}

chrome.windows.onRemoved.addListener(gone => {
    for (const question of questions.values()) if (question.window === gone) question.answer(false);
});

/// What the window of a question asks for, and its answer.
export function answerAsk(address, message) {
    const question = questions.get(new URL(address).search.slice(1));
    if (!question) return null;
    if (message.ask === "question") return {title: question.title, site: question.site, detail: question.detail, who: question.who, isLasting: question.isLasting};
    if (message.ask === "answer") question.answer(message.isYes === true);
    return null;
}
