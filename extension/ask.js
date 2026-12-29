// The questions to the person. Each is a window of the extension, and only that window can answer it.
import {SAYS} from "./kinds.js";

const LONGEST = 110; // seconds
const HOUR = 3600_000; // milliseconds
const questions = new Map();
/// The sites where the person said yes to every deletion for an hour, and until when. A new start of the extension forgets them.
const free = new Map();
export const forgetHours = () => free.clear();

/// What the person said, for the log: "yes", or "yes for 1 hour" for a deletion. Nothing for a no, a closed window, no answer in time and Stop.
export function askPerson(call, {kind, site, detail, isLasting}) {
    if (kind === "delete" && free.get(site) > Date.now()) return Promise.resolve("yes, in the hour");
    const id = crypto.randomUUID();
    return new Promise(done => {
        const question = {title: SAYS[kind], site, detail, isLasting, canLast: kind === "delete", who: call.who, window: null, answer: null};
        const end = answer => {
            if (!questions.delete(id)) return;
            clearTimeout(timer);
            if (question.window) chrome.windows.remove(question.window).catch(() => {});
            if (answer === "hour") free.set(site, Date.now() + HOUR);
            done(answer === "hour" ? "yes for 1 hour" : answer && "yes");
        };
        const timer = setTimeout(() => end(false), LONGEST * 1000);
        question.answer = end;
        questions.set(id, question);
        call.signal.addEventListener("abort", () => end(false), {once: true});
        chrome.windows.create({url: `ask.html?${id}`, type: "popup", width: 480, height: 430, focused: true}).then(made => {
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
    if (message.ask === "question") return {title: question.title, site: question.site, detail: question.detail, who: question.who, isLasting: question.isLasting, canLast: question.canLast};
    if (message.ask === "answer") question.answer(message.isYes === true && (message.isHour === true && question.canLast ? "hour" : true));
    return null;
}
