// The tabs of the extension, their frames, and the debugger that works in them.
import {closedFor, learnAddress, plainHost} from "./guard.js";
import {keepGroups, rules, state} from "./store.js";

const TITLE = "NextEditor", IDLE = 120, KEPT = 300, MOST_FRAMES = 40; // IDLE in seconds
const sessions = new Map();
/// The downloads that tabs began while an agent worked in them, and by tab the end of a debugger that is on its way out.
const began = [], leaving = new Map();
const LONGEST_BEGIN = 60; // seconds until Chrome asks for the name of a download

/// What the model reads as the reason of a no.
export class Refusal extends Error {}

export const siteOf = address => {
    try {
        const url = new URL(address);
        return url.protocol === "file:" ? "a file of this computer" : plainHost(url.host) || url.protocol;
    } catch {
        return "";
    }
};

// ─── The group ──────────────────────────────────────────────────────────────

export async function ourTabs() {
    const {groups} = await state();
    return (await Promise.all(groups.map(groupId => chrome.tabs.query({groupId}).catch(() => [])))).flat();
}

export async function takeTab(tab) {
    const {groups} = await state();
    const here = (await chrome.tabGroups.query({windowId: tab.windowId})).find(group => groups.includes(group.id));
    const group = await chrome.tabs.group(here ? {tabIds: [tab.id], groupId: here.id} : {tabIds: [tab.id], createProperties: {windowId: tab.windowId}});
    if (!here) await chrome.tabGroups.update(group, {title: TITLE, color: "purple"});
    if (!groups.includes(group)) await keepGroups([...groups, group]);
}

export async function leaveTab(id) {
    release(id);
    await chrome.tabs.ungroup([id]);
}

export async function openTab(url) {
    const windows = await chrome.windows.getAll({windowTypes: ["normal"]});
    const last = windows.find(each => each.focused) ?? windows[0];
    const tab = last ? await chrome.tabs.create({windowId: last.id, url, active: true}) : (await chrome.windows.create({url})).tabs[0];
    await takeTab(tab);
    return tab;
}

// ─── The debugger ───────────────────────────────────────────────────────────

const newWait = () => {
    let reject;
    const promise = new Promise((_, no) => reject = no);
    promise.catch(() => {});
    return {promise, reject};
};

const detach = id => chrome.debugger.detach({tabId: id}).catch(() => {});

/// Lets go of a tab: the bar of Chrome and the border go.
export function release(id, why = "The tab was let go") {
    const session = sessions.get(id);
    if (!session) return;
    sessions.delete(id);
    clearTimeout(session.timer);
    session.broken.reject(new Refusal(why));
    chrome.scripting.executeScript({target: {tabId: id}, func: () => globalThis.nextPage?.showBorder({isOn: false})}).catch(() => {});
    // One that is still on its way in sees that its session is gone, and goes out by itself.
    const end = Promise.all([detach(id), session.ready.catch(() => {})]).then(() => leaving.get(id) === end && leaving.delete(id));
    leaving.set(id, end);
}
export const releaseAll = () => [...sessions.keys()].forEach(id => release(id));

/// Lets go of a tab that went to a closed site, also after the last step. One that only a yes opens stays while a call works in it, which asks.
async function leaveClosed(session, url) {
    const closed = closedFor(url || "about:blank", await rules());
    if (closed && !(closed.local && session.isInUse) && sessions.get(session.id) === session) release(session.id, `The page went to another site. ${closed.why}. The tab can only go to another address`);
}

/// What a page wrote or asked for is kept with the address of that page, because it is read only while its site is open.
const EVENTS = {
    // A page that did not load has an address of Chrome, which is closed, and beside it the one that was asked for.
    "Page.frameNavigated"(session, {frame}) { if (!frame.parentId) session.url = frame.unreachableUrl || frame.url, leaveClosed(session, session.url); },
    "Runtime.executionContextCreated"(session, {context}) {
        session.origins.set(context.id, context.origin);
        if (context.origin === `chrome-extension://${chrome.runtime.id}`) session.worlds.set(context.auxData.frameId, context.id); // where page.js runs
    },
    "Runtime.executionContextsCleared"(session) { session.origins.clear(), session.worlds.clear(); },
    "Page.javascriptDialogOpening"(session, {type, message, url}) {
        if (type === "alert") {
            session.said.push({text: message, page: url});
            chrome.debugger.sendCommand({tabId: session.id}, "Page.handleJavaScriptDialog", {accept: true}).catch(() => {});
            return;
        }
        session.dialog = {type, message};
        const problem = new Refusal("The page asks something, and only the person answers it, in Chrome. Go on after that");
        problem.said = message;
        session.broken.reject(problem);
    },
    "Page.javascriptDialogClosed"(session) {
        if (session.dialog) session.dialog = null, session.broken = newWait();
    },
    "Page.downloadWillBegin"(session, {url}) { began.push({url, session, at: Date.now()}); },
    "Runtime.consoleAPICalled"(session, {type, args, executionContextId: id}) { session.console.push({text: `${type}: ${args.map(each => each.value ?? each.unserializableValue ?? each.description ?? each.type).join(" ")}`, page: session.origins.get(id) || session.url}); },
    "Runtime.exceptionThrown"(session, {exceptionDetails: {text, exception, url, lineNumber, executionContextId: id}}) { session.console.push({text: `exception: ${exception?.description ?? text} ${url ?? ""}:${lineNumber}`, page: session.origins.get(id) || session.url}); },
    "Log.entryAdded"(session, {entry}) { session.console.push({text: `${entry.level}: ${entry.text} ${entry.url ?? ""}`, page: session.url}); },
    "Network.requestWillBeSent"(session, {requestId, request, documentURL, type, timestamp, redirectResponse}) {
        if (redirectResponse) learnAddress(redirectResponse.url, redirectResponse.remoteIPAddress, redirectResponse.remotePort);
        if (redirectResponse) session.requests.set(`${requestId} ${timestamp}`, {...session.requests.get(requestId), status: redirectResponse.status});
        session.requests.set(requestId, {method: request.method, url: request.url, page: documentURL, type, start: timestamp});
    },
    "Network.responseReceived"(session, {requestId, response}) {
        learnAddress(response.url, response.remoteIPAddress, response.remotePort);
        Object.assign(session.requests.get(requestId) ?? {}, {status: response.status});
    },
    "Network.loadingFinished"(session, {requestId, encodedDataLength, timestamp}) { Object.assign(session.requests.get(requestId) ?? {}, {size: encodedDataLength, end: timestamp}); },
    "Network.loadingFailed"(session, {requestId, errorText, timestamp}) { Object.assign(session.requests.get(requestId) ?? {}, {status: errorText, end: timestamp}); },
};

chrome.debugger.onEvent.addListener(({tabId}, name, parameters) => {
    const session = sessions.get(tabId);
    if (!session) return;
    EVENTS[name]?.(session, parameters);
    if (session.console.length > KEPT) session.console.shift();
    if (session.requests.size > KEPT) session.requests.delete(session.requests.keys().next().value);
});

async function sessionOf(id) {
    let session = sessions.get(id);
    if (!session) {
        session = {id, url: "", origins: new Map(), worlds: new Map(), console: [], requests: new Map(), said: [], dialog: null, isInUse: true, broken: newWait(), timer: 0};
        sessions.set(id, session);
        session.ready = (async () => {
            await leaving.get(id);
            await chrome.debugger.attach({tabId: id}, "1.3");
            try {
                if (sessions.get(id) !== session) throw new Refusal("The tab was let go");
                session.url = (await chrome.tabs.get(id)).url;
                // It can have gone somewhere else on the way. Nothing of a closed site is asked for.
                const closed = closedFor(session.url || "about:blank", await rules());
                if (closed) throw new Refusal(`${closed.why}. The tab can only go to another address`);
                for (const domain of ["Page", "Runtime", "Log", "Network"]) await chrome.debugger.sendCommand({tabId: id}, `${domain}.enable`);
                // A page in the background is used as one that is seen.
                await chrome.debugger.sendCommand({tabId: id}, "Emulation.setFocusEmulationEnabled", {enabled: true});
            } catch (failure) {
                await detach(id); // or nobody can join this tab again
                throw failure;
            }
        })();
        session.ready.catch(() => sessions.get(id) === session && sessions.delete(id));
    }
    session.isInUse = true;
    clearTimeout(session.timer); // it is in use
    await session.ready;
    return session;
}

/// What of these lines, each with the address of its page, may be read now. A page without an address of its own is open.
export async function readable(lines) {
    const known = await rules();
    return lines.filter(({page}) => !URL.canParse(page) || !closedFor(page, known));
}

/// At the end of a call: the tab is let go when no other one comes for some time.
export function rest(id) {
    const session = sessions.get(id);
    if (!session) return;
    clearTimeout(session.timer);
    session.isInUse = false;
    session.timer = setTimeout(() => release(id), IDLE * 1000);
    leaveClosed(session, session.url);
}

/// Joins a tab that a page of ours opened, before an agent uses it, so that a download which it begins later is known too.
export async function watch({id, url, pendingUrl}) {
    if (closedFor(pendingUrl || url || "about:blank", await rules()) || (await state()).isStopped) return;
    await sessionOf(id);
    rest(id);
}

/// The session of the tab that began a download with one of these addresses. Each is given once.
export function takeDownload(addresses) {
    while (began.length && began[0].at < Date.now() - LONGEST_BEGIN * 1000) began.shift();
    const found = began.findIndex(each => addresses.includes(each.url));
    return found < 0 ? null : began.splice(found, 1)[0].session;
}
export const isWorking = () => sessions.size > 0;

// A tab that a page opens loads before the debugger is there, and here Chrome says too where the answer came from.
chrome.webRequest.onResponseStarted.addListener(({url, ip}) => learnAddress(url, ip), {urls: ["<all_urls>"], types: ["main_frame", "sub_frame"]});

// ─── One tab for one call ───────────────────────────────────────────────────

/// Everything that waits here also ends when the call is stopped, or when the page asks the person something.
export class Page {
    constructor(call, id) {
        this.call = call;
        this.id = id;
    }

    on(promise) {
        return Promise.race([promise, this.call.stopped, ...(this.session ? [this.session.broken.promise] : [])]);
    }

    /// Its tab, when it is still one that may be used and its site is not closed.
    async check() {
        const tab = (await this.on(ourTabs())).find(each => each.id === this.id);
        if (!tab) throw new Refusal(`Tab ${this.id} is not in the group of NextEditor. browser_tabs shows those that are. The person hands one over with a click on the extension`);
        const closed = closedFor(tab.url || tab.pendingUrl || "about:blank", await rules());
        if (closed) {
            release(this.id);
            throw new Refusal(`${closed.why}. The tab can only go to another address`);
        }
        return tab;
    }

    /// Joins the debugger before the tab goes to another address, so that nothing which that begins is missed. Of a page that is closed
    /// nothing may be kept: the tab leaves it first, or `isStaying` and it is joined later.
    async join({isStaying = false} = {}) {
        const leave = async () => (await this.on(chrome.tabs.update(this.id, {url: "about:blank"})), await this.settle());
        const {url} = await this.on(chrome.tabs.get(this.id));
        if (closedFor(url || "about:blank", await rules())) {
            if (isStaying) return;
            release(this.id);
            this.session = null;
            await leave();
        }
        try {
            this.session = await this.on(sessionOf(this.id));
        } catch (failure) {
            if (isStaying || failure instanceof Refusal) throw failure;
            await leave(); // a page of an error of Chrome lets nobody in
            this.session = await this.on(sessionOf(this.id));
        }
    }

    async open() {
        const tab = await this.check();
        this.session = await this.on(sessionOf(this.id));
        if (this.session.dialog) await this.on(new Promise(() => {}));
        return tab;
    }

    send(method, parameters = {}) {
        return this.on(chrome.debugger.sendCommand({tabId: this.id}, method, parameters));
    }

    /// Calls a function of page.js in one frame. Nothing when the frame is gone.
    async inFrame(frameId, name, parameter = {}) {
        const work = chrome.scripting.executeScript({target: {tabId: this.id, frameIds: [frameId]}, func: (name, parameter) => globalThis.nextPage?.[name](parameter), args: [name, parameter]});
        return (await this.on(work.catch(() => [])))[0]?.result;
    }

    /// The frames, each with its place on the page and if its site is closed. A frame without an address has the site of its parent.
    async frames() {
        const all = (await this.on(chrome.webNavigation.getAllFrames({tabId: this.id}))) ?? [], known = await rules(), found = new Map();
        for (const {frameId, parentFrameId, url} of all.sort((left, right) => left.frameId - right.frameId).slice(0, MOST_FRAMES)) found.set(frameId, {id: frameId, parent: parentFrameId, url});
        const addressOf = frame => /^(about|blob|data):/.test(frame.url) && found.has(frame.parent) ? addressOf(found.get(frame.parent)) : frame.url;
        const isClosed = frame => !!closedFor(addressOf(frame), known) || (found.has(frame.parent) && isClosed(found.get(frame.parent)));
        for (const frame of found.values()) frame.site = siteOf(addressOf(frame)), frame.isClosed = isClosed(frame);
        await this.on(Promise.all([...found.keys()].map(frameId => chrome.scripting.executeScript({target: {tabId: this.id, frameIds: [frameId]}, files: ["secrets.js", "page.js"]}).catch(failure => found.get(frameId).isGone = failure.message))));
        if (!found.has(0) || found.get(0).isGone) throw new Refusal(`There is no page here that can be used: it is empty, it did not load, or Chrome asks the person about it. Chrome says: ${found.get(0)?.isGone ?? "no page"}`);
        const frames = [...found.values()].filter(frame => !frame.isGone);
        await this.findPlaces(frames);
        return frames;
    }

    async findPlaces(frames) {
        await Promise.all(frames.map(async frame => frame.place = await this.inFrame(frame.id, "place")));
        const offsetOf = frame => {
            if (!frame.id) return {x: 0, y: 0};
            const parent = frames.find(each => each.id === frame.parent), box = parent?.place?.boxes[frame.place?.number], outer = parent && offsetOf(parent);
            return box && outer ? {x: outer.x + box.x, y: outer.y + box.y} : null;
        };
        for (const frame of frames) frame.offset = offsetOf(frame);
    }

    /// Waits until the page has loaded.
    async settle(longest = 10) {
        await this.on(new Promise(done => setTimeout(done, 120)));
        for (const end = Date.now() + longest * 1000; Date.now() < end;) {
            const tab = await this.on(chrome.tabs.get(this.id).catch(() => null));
            if (!tab || tab.status === "complete") return;
            await this.on(new Promise(done => setTimeout(done, 100)));
        }
    }

    border(parameters) {
        return this.inFrame(0, "showBorder", parameters);
    }
}
