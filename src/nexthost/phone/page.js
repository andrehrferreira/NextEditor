"use strict";
// The page of the phone. All that it shows is the text of others, so nothing here is ever read as HTML.

const $ = id => document.getElementById(id);
const make = (tag, className, ...children) => {
    const node = document.createElement(tag);
    if (className) node.className = className;
    node.append(...children.filter(child => child !== null && child !== undefined && child !== ""));
    return node;
};
const rest = milliseconds => new Promise(done => setTimeout(done, milliseconds));

let state = null;      // what /api/state said last
let place = null;      // {process, session, agent} of the conversation on the screen
let round = 0;         // grows with each change of place, so that an older look ends
let shown = null;      // what /api/conversation said last
let clock = 0;         // of the computer minus the one of this phone, in seconds

// ─── Asking ─────────────────────────────────────────────────────────────────

class NotConnected extends Error {}
class Refused extends Error {
    constructor(message, status) { super(message); this.status = status; }
}

async function ask(path, body, signal) {
    const reply = await fetch(path, body === undefined ? { signal } : { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body), signal });
    const answer = await reply.json();
    if (reply.status === 401) throw new NotConnected(answer.error);
    if (!reply.ok) throw new Refused(answer.error || "That did not work", reply.status);
    return answer;
}

function sayOffline(text) {
    $("offline").textContent = text;
    $("offline").hidden = !text;
}

const now = () => Date.now() / 1000 + clock;
function ago(time) {
    const minutes = Math.max(0, Math.floor((now() - time) / 60));
    return !time ? "" : minutes < 1 ? "just now" : minutes < 60 ? `${minutes} min` : minutes < 2880 ? `${Math.floor(minutes / 60)} h` : `${Math.floor(minutes / 1440)} days`;
}
/// What a question wants, in one line: a permission has only the name of its tool as a title.
const wants = question => (question.agent ? question.agent + " asks: " : "") + (question.kind === "permission" ? `Allow ${question.title}?` : question.title);
const count = (number, one) => `${number} ${one}${number === 1 ? "" : "s"}`;

// ─── The code ───────────────────────────────────────────────────────────────

function showPair() {
    leavePlace();
    $("app").hidden = true;
    $("pair").hidden = false;
    $("code").focus();
}

$("pair-form").addEventListener("submit", async event => {
    event.preventDefault();
    const button = event.target.querySelector("button");
    $("pair-problem").textContent = "";
    $("pair-wait").textContent = "Now press Allow in NextEditor on your computer.";
    button.disabled = true;
    try {
        await ask("/api/pair", { code: $("code").value });
        $("code").value = "";
        followState();
    } catch (problem) { $("pair-problem").textContent = problem instanceof Refused ? problem.message : "No connection to the computer"; }
    $("pair-wait").textContent = "";
    button.disabled = false;
});

$("leave").addEventListener("click", async () => {
    try { await ask("/api/leave", {}); } catch { /* it is not connected either way */ }
    location.hash = "";
    showPair();
});

// ─── The open editors ───────────────────────────────────────────────────────

let isFollowing = false;
async function followState() {
    if (isFollowing) return;
    isFollowing = true;
    for (let version = ""; ;) {
        try {
            const answer = await ask(`/api/state?after=${version}`);
            version = answer.version;
            clock = answer.time - Date.now() / 1000;
            state = answer;
            sayOffline("");
            $("pair").hidden = true;
            if ($("app").hidden) $("app").hidden = false, fitWords();
            drawList();
            drawPlace();
        } catch (problem) {
            if (problem instanceof NotConnected) break;
            sayOffline(problem instanceof Refused ? problem.message : "No connection to the computer. Trying again…");
            version = "";
            await rest(2000);
        }
        while (document.hidden) await rest(500); // a page that nobody sees asks for nothing
    }
    isFollowing = false;
    showPair();
}

const dotOf = talk => talk.question ? "waits" : talk.state === "working" || /running in the background/.test(talk.state) ? "working" : /limit|interrupted/.test(talk.state) ? "failed" : "";

function drawTalk(window, talk) {
    const line = make("button", "talk" + (talk.question ? " waits" : ""),
        make("strong", "", talk.title || "New conversation"),
        make("span", "state", make("i", "dot " + dotOf(talk)), [talk.state, ago(talk.since), talk.model, talk.account].filter(Boolean).join(" · ")),
        talk.question ? make("span", "asks", wants(talk.question), talk.question.detail ? make("code", "", talk.question.detail.split("\n")[0]) : null) : talk.answer ? make("span", "said", talk.answer) : null);
    if ((talk.agents || []).length) line.append(make("span", "chips", ...talk.agents.map(agent => make("span", "chip", agent.task || "Agent"))));
    line.disabled = !talk.session;
    if (place && place.process === window.process && place.session === talk.session) line.setAttribute("aria-current", "true");
    line.addEventListener("click", () => go({ process: window.process, session: talk.session, agent: "" }));
    return line;
}

function drawList() {
    const talks = state.windows.flatMap(window => window.conversations);
    const waiting = talks.filter(talk => talk.question).length, agents = talks.reduce((all, talk) => all + (talk.agents || []).length, 0);
    $("computer").textContent = state.computer;
    $("summary").className = waiting ? "waits" : "";
    $("summary").textContent = waiting ? `${count(waiting, "question")} waiting for you` : state.windows.length ? `${count(state.windows.length, "editor")} open, ${count(agents, "agent")} at work` : "";
    document.title = (waiting ? `(${waiting}) ` : "") + "NextEditor";
    const focused = document.activeElement && $("windows").contains(document.activeElement);
    $("windows").replaceChildren(...state.windows.map(window => make("section", "window",
        make("h2", "", window.project || "No folder", window.inFront ? make("small", "", "in front") : null),
        make("p", "folder", window.folder),
        ...window.conversations.map(talk => drawTalk(window, talk)))));
    if (!state.windows.length) $("windows").append(make("p", "folder", "No editor is open on this computer."));
    if (focused) $("windows").querySelector("[aria-current]")?.focus();
}

// ─── Where the person is ────────────────────────────────────────────────────

const go = to => { location.hash = `/${to.process}/${encodeURIComponent(to.session)}/${encodeURIComponent(to.agent)}`; };

function leavePlace() {
    place = null, shown = null, ++round;
    $("talk").hidden = true;
    $("app").classList.remove("talks");
}

function takePlace() {
    const [, process, session, agent] = location.hash.slice(1).split("/");
    if (!process || !session) return leavePlace(), state && drawList();
    const before = place;
    place = { process: Number(process), session: decodeURIComponent(session), agent: decodeURIComponent(agent || "") };
    shown = null, ++round;
    $("talk").hidden = false;
    $("app").classList.add("talks");
    if (!before || before.session !== place.session) $("words").value = draftOf(place.session), fitWords();
    $("lines").replaceChildren(make("p", "from", "…"));
    lines.clear();
    $("agents").replaceChildren();
    drawQuestion(null);
    sayProblem("");
    if (state) drawList(), drawPlace();
    followTalk(round);
}
addEventListener("hashchange", takePlace);
$("back").addEventListener("click", () => { location.hash = ""; });

const placeNow = () => {
    const window = state?.windows.find(each => each.process === place?.process);
    return { window, talk: window?.conversations.find(each => each.session === place.session) };
};

function drawPlace() {
    if (!place) return;
    const { window, talk } = placeNow();
    $("title").textContent = talk ? talk.title || "New conversation" : "Closed";
    $("where").textContent = talk ? [window.project || "No folder", talk.state, ago(talk.since), talk.model].filter(Boolean).join(" · ") : "This conversation is not open on the computer any more";
    $("say").hidden = !talk || Boolean(place.agent);
    if (!talk?.question) drawQuestion(null);
}

async function followTalk(own) {
    for (let version = ""; own === round;) {
        const { process, session, agent } = place;
        try {
            const answer = await ask(`/api/conversation?process=${process}&session=${encodeURIComponent(session)}&agent=${encodeURIComponent(agent)}&after=${version}`);
            if (own !== round) return;
            version = answer.version;
            if (!answer.isSame) shown = answer, drawLines(), drawAgents(), drawQuestion(answer.question);
        } catch (problem) {
            if (own !== round || problem instanceof NotConnected) return;
            if (problem instanceof Refused && problem.status === 410) return void(drawPlace(), $("lines").replaceChildren(make("p", "from", problem.message)));
            version = "";
            await rest(2000);
        }
        await rest(400);
        while (document.hidden && own === round) await rest(500);
    }
}

// ─── Text ───────────────────────────────────────────────────────────────────

/// Bold, code and links of one line of Markdown. Everything else stays as it is written.
function inline(text) {
    const parts = [];
    let at = 0;
    for (const found of text.matchAll(/`([^`]+)`|\*\*([^*]+)\*\*|\[([^\]]+)\]\((https?:\/\/[^\s)]+)\)|(https?:\/\/[^\s<>)\]]+)/g)) {
        parts.push(text.slice(at, found.index));
        at = found.index + found[0].length;
        if (found[1]) parts.push(make("code", "", found[1]));
        else if (found[2]) parts.push(make("b", "", found[2]));
        else {
            const link = make("a", "", found[3] || found[5]);
            link.href = found[4] || found[5], link.target = "_blank", link.rel = "noopener noreferrer";
            parts.push(link);
        }
    }
    return [...parts, text.slice(at)];
}

function markdown(text) {
    const blocks = [], all = text.split("\n");
    for (let i = 0; i < all.length;) {
        const fence = all[i].match(/^\s*(```+|~~~+)/), item = /^\s*([-*+]|\d+[.)])\s+/;
        if (fence) {
            const code = [];
            for (++i; i < all.length && !all[i].trim().startsWith(fence[1]); ++i) code.push(all[i]);
            blocks.push(make("pre", "", make("code", "", code.join("\n")))), ++i;
        } else if (/^\s*\|/.test(all[i])) {
            const table = [];
            for (; i < all.length && /^\s*\|/.test(all[i]); ++i) table.push(all[i]);
            blocks.push(make("pre", "", table.join("\n")));
        } else if (/^#{1,6}\s/.test(all[i])) {
            blocks.push(make("h3", "", ...inline(all[i++].replace(/^#+\s+/, ""))));
        } else if (item.test(all[i])) {
            const list = make(/^\s*\d/.test(all[i]) ? "ol" : "ul", "");
            if (list.tagName === "OL") list.start = parseInt(all[i], 10);
            for (; i < all.length && item.test(all[i]); ++i) list.append(make("li", "", ...inline(all[i].replace(item, ""))));
            blocks.push(list);
        } else if (all[i].trim()) {
            const paragraph = make("p", "");
            for (let first = true; i < all.length && all[i].trim() && !/^\s*(```|~~~|\||#{1,6}\s)/.test(all[i]) && !item.test(all[i]); ++i, first = false) {
                if (!first) paragraph.append(make("br"));
                paragraph.append(...inline(all[i]));
            }
            if (!paragraph.childNodes.length) paragraph.append(all[i++]); // it only begins as something else
            blocks.push(paragraph);
        } else ++i;
    }
    return blocks;
}

// ─── What was said and done ─────────────────────────────────────────────────

const lines = new Map(); // number of the entry -> {text, node, isOpen}

function drawChange(change) {
    const box = make("pre", "change");
    for (const line of change) box.append(make("span", { "+": "in", "-": "out", "~": "gap" }[line.kind] || "", line.kind === "~" ? "⋯ " + line.text : line.kind + " " + line.text));
    return box;
}

async function openStep(line, tool) {
    const own = round;
    try {
        const step = await ask(`/api/step?process=${place.process}&session=${encodeURIComponent(place.session)}&tool=${encodeURIComponent(tool.id)}`);
        if (own !== round || !line.isOpen) return;
        const parts = [];
        if (step.change.length) parts.push(drawChange(step.change));
        if (step.isCut) parts.push(make("p", "from", "The rest of the change is in the editor"));
        if (step.asked) parts.push(make("pre", "", step.asked));
        if (step.output) parts.push(make("pre", "", step.output));
        if (step.pictures) parts.push(make("p", "from", `${count(step.pictures, "picture")}, to see in the editor`));
        line.more.replaceChildren(...(parts.length ? parts : [make("p", "from", "Nothing more to see yet")]));
    } catch (problem) { if (own === round) line.more.replaceChildren(make("p", "problem", problem.message)); }
}

function drawStep(entry, line) {
    const tool = entry.tool, isAtWork = tool.state === "working" || tool.state === "writing";
    const button = make("button", "", make("i", "dot " + (isAtWork ? "working" : tool.state)),
        make("span", "", make("b", "", tool.name), " ", tool.what, tool.note ? make("i", "", " " + tool.note) : null, tool.progress ? make("i", "", " · " + tool.progress) : null));
    button.type = "button";
    button.setAttribute("aria-expanded", String(line.isOpen));
    line.more = make("div", "more");
    line.more.hidden = !line.isOpen;
    button.addEventListener("click", () => {
        if (tool.agent && !place.agent) return go({ ...place, agent: tool.id });
        line.isOpen = !line.isOpen;
        line.more.hidden = !line.isOpen;
        button.setAttribute("aria-expanded", String(line.isOpen));
        if (line.isOpen) line.more.replaceChildren(make("p", "from", "…")), openStep(line, tool);
    });
    if (line.isOpen) openStep(line, tool);
    return make("div", "step", button, line.more);
}

function drawEntry(entry, line) {
    if (entry.kind === "tool") return drawStep(entry, line);
    const names = { thinking: "Thinking", person: entry.from ? "You, " + entry.from : "", relayed: "From " + (entry.from || "another agent") };
    const box = make("div", "line " + entry.kind, names[entry.kind] ? make("p", "from", names[entry.kind]) : null);
    if (entry.kind === "person") box.append(make("div", "words", entry.text));
    else box.append(...markdown(entry.text));
    if (entry.attachments) box.append(make("p", "from", count(entry.attachments, "attachment")));
    return box;
}

function drawLines() {
    const box = $("lines"), isAtEnd = !lines.size || box.scrollHeight - box.scrollTop - box.clientHeight < 80;
    const order = [];
    for (const entry of shown.entries) {
        const text = JSON.stringify(entry), before = lines.get(entry.number);
        const line = before || { isOpen: false };
        if (line.text !== text) line.text = text, line.node = drawEntry(entry, line);
        lines.set(entry.number, line);
        order.push(line.node);
    }
    const numbers = new Set(shown.entries.map(entry => entry.number));
    for (const number of lines.keys()) if (!numbers.has(number)) lines.delete(number);
    if (shown.earlier) order.unshift(make("p", "from line", `${shown.earlier} earlier, in the editor`));
    if (!order.length) order.push(make("p", "from", "Nothing was said yet"));
    const same = order.length === box.childNodes.length && order.every((node, i) => node === box.childNodes[i]);
    if (!same) box.replaceChildren(...order);
    if (isAtEnd) box.scrollTop = box.scrollHeight;
}

function drawAgents() {
    const all = shown.agents.filter(agent => agent.hasSteps || agent.state === "working" || agent.state === "waiting");
    if (!all.length && !place.agent) return $("agents").replaceChildren();
    const tab = (agent, name, detail, dot) => {
        const button = make("button", "", make("i", "dot " + dot), " ", name, detail ? make("small", "", detail) : null);
        button.type = "button";
        button.setAttribute("role", "tab");
        button.setAttribute("aria-selected", String(place.agent === agent));
        button.addEventListener("click", () => { if (place.agent !== agent) go({ ...place, agent }); });
        return button;
    };
    const left = $("agents").scrollLeft;
    $("agents").replaceChildren(tab("", "Main", shown.isWorking ? "working" : "", shown.isWorking ? "working" : ""),
        ...all.map(agent => tab(agent.tool, agent.name, agent.doing || agent.about || agent.state, shown.question?.agentTool === agent.tool ? "waits" : agent.state === "waiting" ? "" : agent.state)));
    $("agents").scrollLeft = left;
}

// ─── The question ───────────────────────────────────────────────────────────

let asked = ""; // id of the question on the screen
function drawQuestion(question) {
    const box = $("question");
    if (!question) return asked = "", void(box.hidden = true, box.replaceChildren());
    if (asked === question.id && !box.hidden) return;
    asked = question.id;
    const since = Date.now(), { process, session } = place;
    const buttons = question.choices.map((choice, index) => {
        const button = make("button", index === 0 && question.kind !== "choice" ? "primary" : "", choice);
        button.type = "button";
        const isYes = index === 0 && question.kind !== "choice";
        button.disabled = isYes && !question.isWhole;
        let isSure = false;
        button.addEventListener("click", async () => {
            if (Date.now() - since < 700) return; // it came under a finger that was on its way to something else
            if (isYes && question.isRisky && !isSure) {
                isSure = true;
                button.textContent = "Press again to say yes", button.className = "danger";
                return void setTimeout(() => { if (isSure) isSure = false, button.textContent = choice, button.className = "primary"; }, 4000);
            }
            for (const each of buttons) each.disabled = true;
            sayProblem("");
            try {
                await ask("/api/answer", { process, session, id: question.id, choice: index, isSure: true });
                if (asked === question.id) box.replaceChildren(make("p", "from", `Answered: ${choice}`));
            } catch (problem) {
                sayProblem(problem.message);
                asked = "";
                if (place?.session === session && shown?.question?.id === question.id) drawQuestion(question);
            }
        });
        return button;
    });
    box.replaceChildren(...[make("h3", "", wants(question)), question.detail ? make("pre", "", question.detail) : null,
        question.isWhole ? null : make("p", "problem", "This is too long to show whole here. Say yes in the editor."),
        question.choices.length ? make("div", "choices", ...buttons) : make("p", "from", "Answer this one in the editor.")].filter(Boolean));
    box.hidden = false;
}

// ─── Writing ────────────────────────────────────────────────────────────────

function sayProblem(text) {
    $("problem").textContent = text;
    $("problem").hidden = !text;
}
const drafts = new Map();
const draftOf = session => drafts.get(session) || "";
function fitWords() {
    $("words").style.height = "auto";
    $("words").style.height = $("words").scrollHeight + 2 + "px";
}
$("words").addEventListener("input", () => { drafts.set(place.session, $("words").value), fitWords(); });
$("words").addEventListener("keydown", event => {
    const hasKeyboard = matchMedia("(hover: hover)").matches; // on a phone, Enter makes a line
    if (event.key === "Enter" && !event.shiftKey && !event.isComposing && hasKeyboard) event.preventDefault(), $("say").requestSubmit();
});
$("say").addEventListener("submit", async event => {
    event.preventDefault();
    const text = $("words").value, { process, session } = place, button = event.target.querySelector("button");
    if (!text.trim()) return;
    button.disabled = true;
    sayProblem("");
    try {
        await ask("/api/say", { process, session, text });
        drafts.delete(session);
        if (place?.session === session) $("words").value = "", fitWords(), $("lines").scrollTop = $("lines").scrollHeight;
    } catch (problem) { sayProblem(problem.message); }
    button.disabled = false;
});

// The picture in the editor brings the code with it. It is not sent with the address, and does not stay in it.
const brought = location.hash.match(/^#code=(\d{8})$/);
if (brought) history.replaceState(null, "", "/"), $("code").value = brought[1];
else if (location.hash) takePlace();
followState();
