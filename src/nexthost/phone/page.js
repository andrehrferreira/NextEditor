"use strict";
// The page of the phone. All that it shows is the text of others, so nothing here is ever read as HTML.

const $ = id => document.getElementById(id);
const make = (tag, className, ...children) => {
    const node = document.createElement(tag);
    if (className) node.className = className;
    node.append(...children.filter(child => child !== null && child !== undefined && child !== ""));
    return node;
};
const shape = (...paths) => { // one of the small drawings of the page
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("viewBox", "0 0 24 24"), svg.setAttribute("aria-hidden", "true");
    for (const each of paths) svg.append(document.createElementNS(svg.namespaceURI, "path")), svg.lastChild.setAttribute("d", each);
    return svg;
};
const button = (className, press, ...children) => {
    const node = make("button", className, ...children);
    node.type = "button";
    node.addEventListener("click", press);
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
const lasted = seconds => seconds < 60 ? `${Math.max(0, Math.floor(seconds))} s` : seconds < 3600 ? `${Math.floor(seconds / 60)} min` : `${Math.floor(seconds / 3600)} h ${Math.floor(seconds % 3600 / 60)} min`;
const short = number => number < 1000 ? String(number) : number < 99500 ? (number / 1000).toFixed(1).replace(".0", "") + "k" : number < 999500 ? Math.round(number / 1000) + "k" : (number / 1e6).toFixed(1).replace(".0", "") + "M";
/// The face of a conversation or an agent: two letters in the colour of its name.
function face(name, dot, size) {
    const words = name.match(/[\p{L}\p{N}]+/gu) || ["?"];
    let sum = 0;
    for (const letter of name) sum = (sum * 31 + letter.codePointAt(0)) % 9973;
    const node = make("span", `face c${sum % 8} ${size || ""}`, ([...words[0]][0] + (words[1] ? [...words[1]][0] : [...words[0]][1] || "")).toUpperCase(), dot === undefined ? null : make("i", "dot " + dot));
    node.setAttribute("aria-hidden", "true");
    return node;
}
/// The editor speaks of the person. Here it is the one who reads.
const stateOf = talk => talk.state === "waits for the person" ? "waits for you" : talk.state;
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
    const time = make("time", "", ago(talk.since)), dot = dotOf(talk), title = talk.title || "New conversation";
    const words = make("span", "", make("span", "top", make("strong", "", title), time),
        talk.question ? make("span", "asks", wants(talk.question)) : null,
        talk.question?.detail ? make("code", "", talk.question.detail.split("\n")[0]) : null,
        !talk.question && talk.answer ? make("span", "said", talk.answer) : null,
        make("span", "state " + dot, [stateOf(talk), talk.model, talk.account].filter(Boolean).join(" · ")));
    if ((talk.agents || []).length) words.append(make("span", "chips", ...talk.agents.map(agent => make("span", "chip", make("i", "dot working"), agent.task || "Agent"))));
    const line = button("talk" + (talk.question ? " waits" : ""), () => go({ process: window.process, session: talk.session, agent: "" }), face(title, dot), words);
    line.disabled = !talk.session;
    if (place && place.process === window.process && place.session === talk.session) line.setAttribute("aria-current", "true");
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
    // What waits for the person comes first, in its editor and among the editors.
    const isWaiting = window => window.conversations.some(talk => talk.question);
    $("windows").replaceChildren(...[...state.windows].sort((a, b) => isWaiting(b) - isWaiting(a)).map(window => make("section", "window",
        make("header", "", make("h2", "", window.project || "No folder", window.inFront ? make("small", "", "in front") : null), make("p", "folder", window.folder)),
        ...[...window.conversations].sort((a, b) => Boolean(b.question) - Boolean(a.question)).map(talk => drawTalk(window, talk)))));
    if (!state.windows.length) $("windows").append(make("p", "folder", "No editor is open on this computer."));
    if (focused) $("windows").querySelector("[aria-current]")?.focus();
}

// ─── Where the person is ────────────────────────────────────────────────────

const go = to => { location.hash = `/${to.process}/${encodeURIComponent(to.session)}/${encodeURIComponent(to.agent)}`; };
const query = more => new URLSearchParams({ process: place.process, session: place.session, ...more });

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
    $("talk").classList.toggle("in-agent", Boolean(place.agent));
    $("app").classList.add("talks");
    if (!before || before.session !== place.session) $("words").value = draftOf(place.session).text, drawPhotos(), $("open-agents").hidden = $("todos").hidden = true;
    fitWords();
    $("lines").replaceChildren(make("p", "center", "…"));
    lines.clear(), groups.clear(), open.clear(), isAtEnd = true;
    openAgents(false);
    drawQuestion(null);
    sayProblem("");
    if (state) drawList(), drawPlace();
    followTalk(round);
}
addEventListener("hashchange", takePlace);
$("back").addEventListener("click", () => { place?.agent ? go({ ...place, agent: "" }) : location.hash = ""; });

const placeNow = () => {
    const window = state?.windows.find(each => each.process === place?.process);
    return { window, talk: window?.conversations.find(each => each.session === place.session) };
};

function drawPlace() {
    if (!place) return;
    const { window, talk } = placeNow(), agent = place.agent && shown?.agents.find(each => each.tool === place.agent);
    $("title").textContent = agent ? agent.name : talk ? talk.title || "New conversation" : "Closed";
    $("where").textContent = !talk ? "This conversation is not open on the computer any more" : agent ? statsOf(agent, true) : [window.project || "No folder", stateOf(talk), talk.model].filter(Boolean).join(" · ");
    $("say").hidden = !talk || Boolean(place.agent);
    if (!talk?.question) drawQuestion(null);
}

async function followTalk(own) {
    for (let version = ""; own === round;) {
        try {
            const answer = await ask(`/api/conversation?${query({ agent: place.agent, after: version })}`);
            if (own !== round) return;
            version = answer.version;
            if (!answer.isSame) shown = answer, drawLines(), drawAgents(), drawTodos(), drawPlace(), drawSend(), drawQuestion(answer.question);
        } catch (problem) {
            if (own !== round || problem instanceof NotConnected) return;
            if (problem instanceof Refused && problem.status === 410) return void(drawPlace(), $("lines").replaceChildren(make("p", "center", problem.message)));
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
    for (const found of text.matchAll(/`([^`]+)`|\*\*(.+?)\*\*|!?\[([^\]]*)\]\(([^\s)]+)\)|(https?:\/\/[^\s<>)\]]+)|(?<![\w*])\*([^\s*][^*]*)\*(?![\w*])/g)) {
        parts.push(text.slice(at, found.index));
        at = found.index + found[0].length;
        const address = found[4] || found[5];
        if (found[1]) parts.push(make("code", "", found[1]));
        else if (found[2]) parts.push(make("b", "", ...inline(found[2])));
        else if (found[6]) parts.push(make("em", "", found[6]));
        else if (!/^https?:\/\//.test(address)) parts.push(make("code", "", found[3] || address)); // a file of the computer
        else {
            const link = make("a", "", found[3] || address);
            link.href = address, link.target = "_blank", link.rel = "noopener noreferrer";
            parts.push(link);
        }
    }
    return [...parts, text.slice(at)];
}

async function copy(from, text) {
    const before = from.textContent;
    try { await navigator.clipboard.writeText(text), from.textContent = "Copied"; } catch { from.textContent = "This browser does not copy"; }
    setTimeout(() => { from.textContent = before; }, 1500);
}
const copyButton = text => button("copy", event => copy(event.currentTarget, text), "Copy");

const kItem = /^(\s*)([-*+]|\d+[.)])\s+/;
const widthOf = space => space.replace(/\t/g, "    ").length;
function listFrom(all, at) {
    const first = all[at].match(kItem), depth = widthOf(first[1]), list = make(/\d/.test(first[2]) ? "ol" : "ul", "");
    if (list.tagName === "OL") list.start = parseInt(first[2], 10);
    for (; at < all.length;) {
        const item = all[at].match(kItem);
        if (item && widthOf(item[1]) > depth + 1 && list.lastChild) {
            const [inner, next] = listFrom(all, at);
            list.lastChild.append(inner), at = next;
        } else if (item && widthOf(item[1]) >= depth - 1) {
            const box = all[at].slice(item[0].length).match(/^\[([ xX])\]\s+/);
            list.append(make("li", "", box ? (box[1] === " " ? "☐ " : "☑ ") : null, ...inline(all[at].slice(item[0].length + (box ? box[0].length : 0))))), ++at;
        } else if (!item && /^\s{2,}\S/.test(all[at]) && !/^\s*(```|~~~)/.test(all[at])) {
            list.lastChild.append(make("br"), ...inline(all[at].trim())), ++at; // the item goes on
        } else break;
    }
    return [list, at];
}

const cellsOf = line => line.trim().replace(/^\||\|$/g, "").split(/(?<!\\)\|/).map(cell => cell.trim().replace(/\\\|/g, "|"));
function tableFrom(rows) {
    const hasHead = rows.length > 1 && /^[\s|:-]+$/.test(rows[1]) && rows[1].includes("-");
    const body = (hasHead ? rows.slice(2) : rows).map(row => make("tr", "", ...cellsOf(row).map(cell => make("td", "", ...inline(cell)))));
    return make("div", "table", make("table", "", hasHead ? make("thead", "", make("tr", "", ...cellsOf(rows[0]).map(cell => make("th", "", ...inline(cell))))) : null, make("tbody", "", ...body)));
}

function markdown(text) {
    const blocks = [], all = text.split("\n");
    for (let i = 0; i < all.length;) {
        const fence = all[i].match(/^\s*(```+|~~~+)\s*([\w+#.-]*)/);
        if (fence) {
            const code = [];
            for (++i; i < all.length && !all[i].trim().startsWith(fence[1]); ++i) code.push(all[i]);
            blocks.push(make("div", "code", make("header", "", make("span", "", fence[2] || "code"), copyButton(code.join("\n"))), make("pre", "", make("code", "", code.join("\n"))))), ++i;
        } else if (/^\s*\|/.test(all[i])) {
            const rows = [];
            for (; i < all.length && /^\s*\|/.test(all[i]); ++i) rows.push(all[i]);
            blocks.push(tableFrom(rows));
        } else if (/^#{1,6}\s/.test(all[i])) {
            blocks.push(make("h3", "", ...inline(all[i++].replace(/^#+\s+/, ""))));
        } else if (/^\s*([-*_])(\s*\1){2,}\s*$/.test(all[i])) {
            blocks.push(make("hr", "")), ++i;
        } else if (/^\s*>/.test(all[i])) {
            const quote = [];
            for (; i < all.length && /^\s*>/.test(all[i]); ++i) quote.push(all[i].replace(/^\s*>\s?/, ""));
            blocks.push(make("blockquote", "", ...quote.flatMap((line, each) => each ? [make("br"), ...inline(line)] : inline(line))));
        } else if (kItem.test(all[i])) {
            const [list, next] = listFrom(all, i);
            blocks.push(list), i = next;
        } else if (all[i].trim()) {
            const paragraph = make("p", "", ...inline(all[i++]));
            for (; i < all.length && all[i].trim() && !/^\s*(```|~~~|\||>|#{1,6}\s)/.test(all[i]) && !kItem.test(all[i]); ++i) paragraph.append(make("br"), ...inline(all[i]));
            blocks.push(paragraph);
        } else ++i;
    }
    return blocks;
}

// ─── Pictures ───────────────────────────────────────────────────────────────

/// The pictures of an entry. The browser asks for each one when it comes near the screen.
function picturesOf(entry) {
    const strip = make("div", "pictures" + (entry.pictures === 1 ? " one" : ""));
    for (let index = 0; index < entry.pictures; ++index) {
        const picture = make("img", "");
        picture.alt = `Picture ${index + 1}, press to see it large`;
        picture.loading = "lazy";
        const frame = button("", () => showLarge(picture.src), picture);
        picture.addEventListener("load", () => { if (isAtEnd) toEnd(); });
        picture.addEventListener("error", () => frame.replaceWith(make("p", "gone", "This picture is not there any more")));
        picture.src = "/api/picture?" + query(entry.tool ? { tool: entry.tool.id, index } : { agent: place.agent, number: entry.number, index });
        strip.append(frame);
    }
    return strip;
}

function showLarge(source) {
    $("large").firstChild.src = source;
    $("large").classList.remove("whole");
    $("large").showModal();
}
$("large").addEventListener("click", event => event.target === $("large").firstChild ? $("large").classList.toggle("whole") : $("large").close());

// ─── What was said and done ─────────────────────────────────────────────────

const lines = new Map();  // number of an entry -> {text, node, strip}
const groups = new Map(); // number of the first entry of the steps together -> {text, node}
const open = new Set();   // what the person opened: "g12", "s12"

/// A button that shows and hides what is under it, and remembers it while the conversation is on the screen.
function opener(key, box, whenOpened, ...children) {
    const node = button("", () => {
        open.has(key) ? open.delete(key) : open.add(key);
        show();
    }, ...children);
    const show = () => {
        box.hidden = !open.has(key);
        node.setAttribute("aria-expanded", String(!box.hidden));
        if (!box.hidden) whenOpened?.();
    };
    show();
    return node;
}
const turnMark = () => { const mark = shape("M9 6l6 6-6 6"); mark.classList.add("turn"); return mark; };

function drawChange(change) {
    const box = make("pre", "change");
    for (const line of change) box.append(make("span", { "+": "in", "-": "out", "~": "gap" }[line.kind] || "", line.kind === "~" ? "⋯ " + line.text : line.kind + " " + line.text));
    return box;
}

async function openStep(box, tool) {
    const own = round;
    if (!box.childNodes.length) box.append(make("p", "from", "…"));
    try {
        const step = await ask(`/api/step?${query({ tool: tool.id })}`);
        if (own !== round) return;
        const parts = [];
        if (step.change.length) parts.push(drawChange(step.change));
        if (step.isCut) parts.push(make("p", "from", "The rest of the change is in the editor"));
        if (step.asked) parts.push(make("pre", "", step.asked));
        if (step.output) parts.push(make("pre", "", step.output));
        box.replaceChildren(...(parts.length ? parts : [make("p", "from", "Nothing more to see yet")]));
    } catch (problem) { if (own === round) box.replaceChildren(make("p", "wrong", problem.message)); }
}

const isAtWork = tool => tool.state === "working" || tool.state === "writing";
const whatOf = tool => make("span", "what", make("b", "", tool.name), " ", tool.what, tool.note ? make("i", "", " " + tool.note) : null, tool.progress ? make("i", "", " · " + tool.progress) : null);

function drawStep(entry) {
    const more = make("div", "more");
    return make("div", "step", opener("s" + entry.number, more, () => openStep(more, entry.tool), make("i", "dot " + entry.tool.state), whatOf(entry.tool), turnMark()), more);
}

function statsOf(agent, isWhole) {
    const isOver = agent.state !== "working" && agent.state !== "waiting";
    const time = agent.began ? lasted((isOver ? agent.since : now()) - agent.began) : "";
    return [time, agent.tokens ? `${short(agent.tokens)} tokens` : "", agent.tools ? count(agent.tools, "tool") : "", isWhole ? agent.model : "", isWhole && agent.cache ? `${short(agent.cache)} from the cache` : ""].filter(Boolean).join(" · ");
}

function drawAgent(agent, name, about) {
    const waits = agent && shown.question?.agentTool === agent.tool, doing = waits ? "Waits for your answer" : agent?.state === "working" ? agent.doing : "";
    return [face(name, waits ? "waits" : agent ? agent.state === "waiting" ? "" : agent.state : ""),
        make("span", "", make("span", "", make("b", "", name), agent?.model ? make("span", "model", agent.model) : null), about ? make("small", "", about) : null,
            doing ? make("small", waits ? "waits" : "doing", doing) : null, agent && statsOf(agent) ? make("small", "stats", statsOf(agent)) : null), turnMark()];
}

/// A long text shows its beginning only, until the person opens it.
function shorten(key, box, isLong, className) {
    if (!isLong) return null;
    const show = () => { box.classList.toggle(className, !open.has(key)), more.textContent = open.has(key) ? "Show less" : "Show all"; };
    const more = button("more-words", () => { open.has(key) ? open.delete(key) : open.add(key); show(); }, "");
    show();
    return more;
}

function drawEntry(entry, line, isLast) {
    const key = "e" + entry.number, files = (entry.files || []).map(name => make("span", "chip", name));
    const text = entry.text, strip = entry.pictures ? line.strip : null;
    if (entry.kind === "person") {
        const box = make("div", "mine" + (text ? "" : " bare"), strip, text ? make("div", "words", text) : null);
        const more = shorten(key, box, text.length > 900 || text.split("\n").length > 14, "long");
        box.append(...[more, files.length ? make("div", "chips", ...files) : null, entry.from ? make("p", "from", entry.from) : null].filter(Boolean));
        return box;
    }
    if (entry.kind === "thinking") {
        const box = make("div", "", ...markdown(text));
        return make("div", "thinking", opener(key, box, null, entry.isLive ? "Thinking…" : "Thought"), box);
    }
    const body = make("div", "body", ...markdown(text), strip);
    if (entry.kind === "relayed") {
        const name = entry.from || "Another agent";
        return make("div", "relayed", make("header", "", face(name, undefined, "small"), name), body, shorten(key, body, text.length > 700 || text.split("\n").length > 10, "short"));
    }
    return make("div", entry.kind === "text" ? "answer" : "note " + entry.kind, body, isLast ? copyButton(text) : null);
}

/// The steps between two answers stand together in one line, which says what goes on and opens to all of them.
function drawSteps(entries) {
    const tools = entries.filter(entry => entry.tool), strips = entries.filter(entry => entry.pictures).map(entry => lines.get(entry.number).strip);
    const nodes = entries.map(entry => lines.get(entry.number).node);
    if (entries.length === 1) return make("div", "", make("div", "steps", nodes[0]), ...strips);
    const atWork = tools.findLast(entry => isAtWork(entry.tool)), failed = tools.filter(entry => entry.tool.state === "failed").length, names = new Map();
    for (const { tool } of tools) names.set(tool.name, (names.get(tool.name) || 0) + 1);
    const what = atWork ? whatOf(atWork.tool) : make("span", "what", make("b", "", count(tools.length, "step")), " ", make("i", "", [...names].slice(0, 4).map(([name, times]) => times > 1 ? `${name} ×${times}` : name).join(", ")));
    const all = make("div", "all", ...nodes);
    return make("div", "", make("div", "steps", opener("g" + entries[0].number, all, null, make("i", "dot " + (atWork ? "working" : tools.at(-1).tool.state)), what, atWork ? make("i", "", `${tools.length}`) : failed ? make("i", "wrong", `${failed} failed`) : null, turnMark()), all), ...strips);
}

const waitingWords = new Map(); // session -> what was sent and is not in the conversation yet: [{text, photos, after}]
function drawWaiting() {
    const wait = place.agent ? [] : waitingWords.get(place.session) || [];
    const left = wait.filter(one => !shown.entries.some(entry => entry.kind === "person" && entry.number > one.after && (!one.text || entry.text.includes(one.text.slice(0, 200)))));
    if (wait.length) waitingWords.set(place.session, left);
    return left.map(one => one.node ||= make("div", "mine waits", one.photos ? make("p", "from", count(one.photos, "picture")) : null, one.text ? make("div", "words", one.text) : null, make("p", "from", "Sent, Claude reads it next")));
}

let isAtEnd = true;
const nowLine = make("div", "now", make("i", "dot working"), make("span", ""));
function drawLines() {
    // A message from a phone that is only pictures says so to Claude. Here the pictures are enough.
    const box = $("lines"), order = [], all = shown.entries.filter((entry, i, every) => !(entry.kind === "person" && entry.text === "[picture]" && every[i + 1]?.pictures)), isFirst = !lines.size;
    let steps = [];
    const endSteps = () => {
        if (!steps.length) return;
        const key = steps[0].number, text = JSON.stringify(steps), group = groups.get(key) || {};
        if (group.text !== text) group.text = text, group.node = steps.some(entry => entry.tool) ? drawSteps(steps) : make("div", "", ...steps.map(entry => lines.get(entry.number).node));
        groups.set(key, group), order.push(group.node), steps = [];
    };
    all.forEach((entry, i) => {
        const next = all[i + 1], isLast = entry.kind === "text" && !entry.isLive && (next ? next.kind === "person" || next.kind === "relayed" : !shown.isWorking);
        const agent = entry.tool?.agent && shown.agents.find(each => each.tool === entry.tool.id);
        const line = lines.get(entry.number) || {}, text = JSON.stringify([entry, isLast, agent, agent && shown.question?.agentTool]);
        if (line.text !== text) {
            if (line.pictures !== entry.pictures) line.pictures = entry.pictures, line.strip = entry.pictures ? picturesOf(entry) : null;
            line.text = text;
            line.node = entry.tool?.agent ? button("agent", () => go({ ...place, agent: entry.tool.id }), ...drawAgent(agent || { state: entry.tool.state }, entry.tool.agent, agent?.about || entry.tool.what)) : entry.tool ? drawStep(entry) : drawEntry(entry, line, isLast);
        }
        lines.set(entry.number, line);
        if ((entry.tool && !entry.tool.agent) || entry.kind === "thinking") return void steps.push(entry);
        endSteps();
        order.push(line.node);
    });
    endSteps();
    const numbers = new Set(all.map(entry => entry.number));
    for (const number of lines.keys()) if (!numbers.has(number)) lines.delete(number);
    if (shown.earlier) order.unshift(make("p", "center", `${shown.earlier} earlier, in the editor`));
    order.push(...drawWaiting());
    const agent = place.agent && shown.agents.find(each => each.tool === place.agent);
    if ((agent ? agent.state === "working" : shown.isWorking && !place.agent) && !shown.question) order.push(nowLine), tick();
    if (!order.length) order.push(make("p", "center", "Nothing was said yet"));
    const same = order.length === box.childNodes.length && order.every((node, i) => node === box.childNodes[i]);
    if (!same) box.replaceChildren(...order);
    if (isFirst || isAtEnd) toEnd();
}

function toEnd() { $("lines").scrollTop = $("lines").scrollHeight; }
$("to-end").addEventListener("click", toEnd);
let lastTop = 0;
$("lines").addEventListener("scroll", () => {
    const box = $("lines");
    if (box.scrollHeight - box.scrollTop - box.clientHeight < 80) isAtEnd = true;
    else if (box.scrollTop < lastTop - 2) isAtEnd = false; // only the person goes up. A picture that came makes it longer below
    lastTop = box.scrollTop;
    $("to-end").hidden = isAtEnd || !$("question").hidden;
});
new ResizeObserver(() => { if (isAtEnd) toEnd(); }).observe($("lines")); // the keyboard came, or a question

/// The times go on between two looks.
function tick() {
    if (!place || !shown || document.hidden) return;
    const agent = shown.agents.find(each => each.tool === place.agent), since = agent ? agent.began : placeNow().talk?.since;
    nowLine.lastChild.textContent = "Working" + (since ? " · " + lasted(now() - since) : "");
    if (agent) $("where").textContent = statsOf(agent, true);
    if (!$("agents").hidden) for (const row of $("agents").querySelectorAll("[data-tool]")) {
        const each = shown.agents.find(one => one.tool === row.dataset.tool), stats = row.querySelector(".stats");
        if (each && stats) stats.textContent = statsOf(each);
    }
}
setInterval(tick, 1000);

// ─── The agents ─────────────────────────────────────────────────────────────

function openAgents(isOpen) {
    $("agents").hidden = !isOpen;
    $("open-agents").setAttribute("aria-expanded", String(isOpen));
    if (isOpen) drawAgents(), $("todos").open = false;
}
$("open-agents").addEventListener("click", () => openAgents($("agents").hidden));

/// Each agent under the one that began it.
function treeOf(agents) {
    const rows = [], isThere = new Set(agents.map(agent => agent.tool));
    const add = (parent, depth) => {
        for (const agent of agents)
            if (!rows.some(row => row.agent === agent) && (isThere.has(agent.parent) ? agent.parent : "") === parent) rows.push({ agent, depth }), add(agent.tool, depth + 1);
    };
    add("", 0);
    return rows;
}

function drawAgents() {
    const all = shown.agents, atWork = all.filter(agent => agent.state === "working").length;
    $("open-agents").hidden = !all.length;
    $("open-agents").replaceChildren(face(all[0]?.name || "?", atWork ? "working" : "", "small"), count(all.length, "agent"));
    if ($("agents").hidden) return;
    if (!all.length) return openAgents(false);
    const sum = name => all.reduce((whole, agent) => whole + (agent[name] || 0), 0);
    const row = (tool, className, ...children) => {
        const node = button("agent " + className, () => { openAgents(false); if (place.agent !== tool) go({ ...place, agent: tool }); }, ...children);
        if (tool) node.dataset.tool = tool;
        if (place.agent === tool) node.setAttribute("aria-current", "true");
        return node;
    };
    const top = $("agents").scrollTop, used = [shown.tokens ? `${short(shown.tokens)} tokens` : "", shown.context ? `${short(shown.context)} in its context` : ""].filter(Boolean).join(" · ");
    $("agents").replaceChildren(
        make("div", "all", ...[["agents", all.length], ["at work", atWork], ["tools used", short(sum("tools"))], ["tokens", short(sum("tokens"))]].map(([name, number]) => make("span", "", make("b", "", String(number)), name))),
        row("", "", face(placeNow().talk?.title || "Main", shown.isWorking ? "working" : ""), make("span", "", make("b", "", "Main conversation"), used ? make("small", "", used) : null), turnMark()),
        ...treeOf(all).map(({ agent, depth }) => row(agent.tool, `in-${Math.min(3, depth + 1)}`, ...drawAgent(agent, agent.name, agent.about))));
    $("agents").scrollTop = top;
}

function drawTodos() {
    const all = place.agent ? [] : shown.todos, done = all.filter(step => step.state === "done").length, doing = all.find(step => step.state === "working");
    $("todos").hidden = !all.length || done === all.length;
    $("todos").firstChild.textContent = `${done} of ${all.length} done${doing ? " · " + doing.text : ""}`;
    $("todos").lastChild.replaceChildren(...all.map(step => make("li", step.state, make("i", "dot " + (step.state === "waiting" ? "" : step.state)), make("span", "", step.text))));
}

// ─── The question ───────────────────────────────────────────────────────────

let asked = ""; // id of the question on the screen
function drawQuestion(question) {
    const box = $("question");
    if (!question) return asked = "", void(box.hidden = true, box.replaceChildren());
    $("to-end").hidden = true;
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
        question.isWhole ? null : make("p", "wrong", "This is too long to show whole here. Say yes in the editor."),
        question.choices.length ? make("div", "choices", ...buttons) : make("p", "from", "Answer this one in the editor.")].filter(Boolean));
    box.hidden = false;
}

// ─── Writing ────────────────────────────────────────────────────────────────

const kMostPhotos = 6, kWidest = 1568; // what the model looks at

function sayProblem(text) {
    $("problem").textContent = text;
    $("problem").hidden = !text;
}
const drafts = new Map(); // session -> {text, photos: [{data, address}]}
const draftOf = session => drafts.get(session) || drafts.set(session, { text: "", photos: [] }).get(session);
function fitWords() {
    $("words").style.height = "auto";
    $("words").style.height = $("words").scrollHeight + "px";
    drawSend();
}
$("words").addEventListener("input", () => { draftOf(place.session).text = $("words").value, fitWords(); });
$("words").addEventListener("keydown", event => {
    const hasKeyboard = matchMedia("(hover: hover)").matches; // on a phone, Enter makes a line
    if (event.key === "Enter" && !event.shiftKey && !event.isComposing && hasKeyboard && hasWords()) event.preventDefault(), $("say").requestSubmit();
});

const hasWords = () => Boolean(place && ($("words").value.trim() || draftOf(place.session).photos.length));
let isSending = false;
/// With nothing written, the button stops what Claude does.
function drawSend() {
    const stops = Boolean(shown?.isWorking) && !hasWords();
    $("send").classList.toggle("stops", stops);
    $("send").setAttribute("aria-label", stops ? "Stop Claude" : "Send");
    $("send").disabled = isSending || (!stops && !hasWords());
}

/// A photo in the size that the model looks at, so that it goes fast on the way too.
async function shrink(file) {
    const picture = await createImageBitmap(file), scale = Math.min(1, kWidest / Math.max(picture.width, picture.height)), canvas = make("canvas", "");
    canvas.width = Math.max(1, Math.round(picture.width * scale)), canvas.height = Math.max(1, Math.round(picture.height * scale));
    const pen = canvas.getContext("2d");
    pen.fillStyle = "#fff", pen.fillRect(0, 0, canvas.width, canvas.height), pen.drawImage(picture, 0, 0, canvas.width, canvas.height);
    const blob = await new Promise(done => canvas.toBlob(done, "image/jpeg", .88));
    const reader = new FileReader();
    await new Promise((done, fail) => { reader.onload = done, reader.onerror = fail, reader.readAsDataURL(blob); });
    return { data: reader.result.slice(reader.result.indexOf(",") + 1), address: URL.createObjectURL(blob) };
}

function drawPhotos() {
    const { photos } = draftOf(place.session);
    $("sent-with").hidden = !photos.length;
    $("sent-with").replaceChildren(...photos.map(photo => {
        const picture = make("img", "");
        picture.src = photo.address, picture.alt = "Goes with the message";
        const away = button("round", () => { photos.splice(photos.indexOf(photo), 1), URL.revokeObjectURL(photo.address), drawPhotos(); }, shape("M6 6l12 12M18 6L6 18"));
        away.setAttribute("aria-label", "Take this picture away");
        return make("div", "", picture, away);
    }));
    drawSend();
}

async function addPhotos(files) {
    const { session } = place, { photos } = draftOf(session);
    sayProblem("");
    for (const file of files) {
        if (photos.length >= kMostPhotos) { sayProblem(`A message takes ${kMostPhotos} pictures at most`); break; }
        try { photos.push(await shrink(file)); } catch { sayProblem("This browser cannot read that picture"); }
    }
    if (place?.session === session) drawPhotos();
}
$("photos").addEventListener("change", async () => { const files = [...$("photos").files]; $("photos").value = ""; await addPhotos(files); });
$("words").addEventListener("paste", event => {
    const files = [...(event.clipboardData?.files || [])].filter(file => file.type.startsWith("image/"));
    if (files.length) event.preventDefault(), addPhotos(files);
});

$("say").addEventListener("submit", async event => {
    event.preventDefault();
    if (isSending) return;
    const { process, session } = place, draft = draftOf(session), text = $("words").value, stops = !hasWords();
    if (stops && !shown?.isWorking) return;
    isSending = true;
    drawSend();
    sayProblem("");
    try {
        if (stops) await ask("/api/stop", { process, session });
        else {
            const after = Math.max(-1, ...(place.agent ? [] : shown?.entries || []).map(entry => entry.number)), photos = [...draft.photos];
            await ask("/api/say", { process, session, text, pictures: photos.map(photo => photo.data) });
            for (const photo of photos) URL.revokeObjectURL(photo.address);
            draft.text = "", draft.photos = [];
            waitingWords.set(session, [...(waitingWords.get(session) || []), { text: text.trim(), photos: photos.length, after }]);
            if (place?.session === session) $("words").value = "", drawPhotos(), fitWords(), isAtEnd = true, shown && drawLines();
        }
    } catch (problem) { sayProblem(problem instanceof TypeError ? "No connection to the computer" : problem.message); }
    isSending = false;
    drawSend();
});

// The picture in the editor brings the code with it. It is not sent with the address, and does not stay in it.
const brought = location.hash.match(/^#code=(\d{8})$/);
if (brought) history.replaceState(null, "", "/"), $("code").value = brought[1];
else if (location.hash) takePlace();
followState();
