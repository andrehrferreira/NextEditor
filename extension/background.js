// Joins the bridge, the calls of the agents and the pages of the extension.
import {answerAsk, askPerson} from "./ask.js";
import {change, keepStopped, note, rules, state} from "./store.js";
import {CLOSED, addressForLog, hostFrom, plainHost} from "./guard.js";
import {Refusal, isOurDownload, isWorking, leaveTab, ourTabs, releaseAll, siteOf, takeTab} from "./tabs.js";
import {framed} from "./frame.js";
import {TOOLS, forget} from "./tools.js";

const BRIDGE = "com.nexteditor.browser", AGAIN = "bridge";
const STOPPED = "The person pressed Stop. Nothing works in the browser until they let it work again, in the extension. Do not look for another way: ask them";
const CHANGED = "The files of the extension changed on this computer. Nothing works in the browser until the person loads them, with a click on the extension. That is only for them: ask them";
const calls = new Map();
let port = null, problem = "";
/// A number for the files of the extension as they are on the disk, from the bridge, and if it is another one than the person agreed to.
let files = "", isChanged = false, compared = Promise.resolve();

// ─── The bridge ─────────────────────────────────────────────────────────────

function connect() {
    if (port) return;
    port = chrome.runtime.connectNative(BRIDGE);
    problem = "";
    port.onMessage.addListener(take);
    port.onDisconnect.addListener(() => {
        problem = chrome.runtime.lastError?.message ?? "The bridge ended";
        port = null;
        stopCalls("The bridge to the editor ended");
        showIcon();
    });
    showIcon();
}

function take(message) {
    if ("files" in message) return compare(message.files);
    if ("cancel" in message) return calls.get(message.cancel)?.stop("The one that asked is gone");
    if ("id" in message) handle(message);
}

/// The first files are those that the person loaded. Others wait for a yes, also after a new start of Chrome, which loads them by itself.
function compare(now) {
    files = now;
    compared = compared.then(async () => {
        const {agreedFiles} = await chrome.storage.local.get({agreedFiles: ""});
        if (!agreedFiles && now) await chrome.storage.local.set({agreedFiles: now});
        isChanged = !now || (!!agreedFiles && agreedFiles !== now);
        if (isChanged) stopCalls(CHANGED);
        showIcon();
    });
}

function stopCalls(why) {
    for (const call of calls.values()) call.stop(why);
}

async function handle({id, process, request}) {
    const stopper = new AbortController();
    const call = {id, process, who: String(request?.who ?? "an agent").replace(/\s+/g, " ").slice(0, 60), signal: stopper.signal};
    call.stopped = new Promise((_, reject) => call.stop = why => {
        reject(new Refusal(why));
        stopper.abort();
    });
    call.stopped.catch(() => {});
    call.ask = askPerson;
    call.note = (what, address) => note(call.who, what, addressForLog(address));
    calls.set(id, call);
    showIcon();
    let answer;
    try {
        if ((await state()).isStopped) throw new Refusal(STOPPED);
        await compared;
        if (isChanged || !files) throw new Refusal(CHANGED);
        const tool = Object.hasOwn(TOOLS, request.method) && TOOLS[request.method];
        if (!tool) throw new Refusal(`There is no tool ${request.method}`);
        answer = {result: await tool(call, request.parameters ?? {})};
    } catch (failure) {
        answer = {error: failure.message + (failure.said ? `\n${framed("dialog", failure.said.slice(0, 500))}` : "")};
    }
    calls.delete(id);
    port?.postMessage({id, ...answer});
    showIcon();
}

// ─── Stop ───────────────────────────────────────────────────────────────────

async function stop() {
    stopCalls(STOPPED);
    releaseAll();
    await keepStopped(true);
    stopCalls(STOPPED); // one that came meanwhile
    note("The person", "stop", "");
    showIcon();
}

chrome.debugger.onDetach.addListener(({tabId}, reason) => {
    if (reason === "canceled_by_user") stop();
    else forget(tabId);
});

async function showIcon() {
    const {isStopped} = await state();
    await chrome.action.setBadgeText({text: isStopped ? "■" : isChanged ? "new" : calls.size ? "•••" : port ? "" : "!"});
    await chrome.action.setBadgeBackgroundColor({color: isStopped || isChanged || !port ? "#c0392b" : "#7c5cff"});
}

// ─── Downloads ──────────────────────────────────────────────────────────────

/// If a download can be one of an agent. Chrome does not say which tab began it, so while one works each is asked about, and later
/// those of the sites that its tabs have.
async function isOfAgent(item) {
    if (calls.size || isWorking()) return true;
    const sites = new Set([item.referrer, item.url, item.finalUrl].map(siteOf).filter(Boolean));
    return (await ourTabs()).some(tab => sites.has(siteOf(tab.url)));
}

chrome.downloads.onDeterminingFilename.addListener((item, suggest) => {
    (async () => {
        if (!await isOfAgent(item)) return suggest();
        const addresses = [item.url, item.finalUrl];
        for (let i = 0; i < 6 && !isOurDownload(addresses); ++i) await new Promise(done => setTimeout(done, 50));
        const session = isOurDownload(addresses);
        if (session) session.downloads = session.downloads.filter(each => !addresses.includes(each));
        await chrome.downloads.pause(item.id).catch(() => {});
        const call = [...calls.values()][0] ?? {who: "an agent", signal: new AbortController().signal};
        const isYes = await askPerson(call, {kind: "download", site: siteOf(item.finalUrl || item.url), detail: item.filename.slice(0, 200) + (session ? "" : "\n\nIt can also be one that you began yourself.")});
        note(call.who, isYes ? "download" : "download refused", addressForLog(item.finalUrl || item.url));
        session?.said.push({text: isYes ? "The person allowed the download" : "The person refused the download", page: ""});
        if (isYes) {
            suggest();
            return chrome.downloads.resume(item.id).catch(() => {});
        }
        await chrome.downloads.cancel(item.id).catch(() => {});
        suggest();
        // A small file can have ended before it was paused.
        const [left] = await chrome.downloads.search({id: item.id});
        if (left?.state === "complete") await chrome.downloads.removeFile(item.id).catch(() => {});
    })();
    return true;
});

/// A page that an agent uses opens a tab: it belongs to the same work.
chrome.tabs.onCreated.addListener(async tab => {
    if (!tab.openerTabId || !calls.size || !(await ourTabs()).some(each => each.id === tab.openerTabId)) return;
    if ((await chrome.windows.get(tab.windowId)).type === "normal") await takeTab(tab).catch(() => {});
});

// ─── The pages of the extension ─────────────────────────────────────────────

const LISTS = ["closed", "local", "scripts"];
const OF_PERSON = {
    async state() {
        const [tab] = await chrome.tabs.query({active: true, lastFocusedWindow: true});
        const now = await state(), known = await rules();
        return {isConnected: !!port, problem, isStopped: now.isStopped, isChanged, isWorking: calls.size > 0, rules: known, always: CLOSED, tab: tab && {id: tab.id, host: hostFrom(tab.url ?? ""), isOurs: now.groups.includes(tab.groupId)}};
    },
    log: async () => (await chrome.storage.local.get({log: []})).log.toReversed(),
    clearLog: () => chrome.storage.local.set({log: []}),
    stop,
    async goOn() {
        await keepStopped(false);
        connect();
        showIcon();
    },
    connect,
    /// The person takes the files that are on the disk now.
    async useFiles() {
        if ((await state()).isStopped) return {problem: "It is stopped. Let it work again first"};
        await compared;
        await chrome.storage.local.set({agreedFiles: files});
        releaseAll();
        setTimeout(() => chrome.runtime.reload(), 100); // after this answer
        return {};
    },
    give: async ({tab}) => takeTab(await chrome.tabs.get(tab)),
    takeBack: ({tab}) => leaveTab(tab),
    async change({list, host, isIn}) {
        const plain = hostFrom(host);
        if (!LISTS.includes(list) || !plain) return {problem: "That is not a site"};
        await change(list, isIn ? plain : plainHost(host), isIn);
        return {};
    },
    files: ({isOn}) => chrome.storage.local.set({files: isOn === true}),
};

chrome.runtime.onMessage.addListener((message, sender, answer) => {
    if (sender.id !== chrome.runtime.id) return;
    const from = name => sender.url?.startsWith(chrome.runtime.getURL(name));
    if (from("ask.html")) return void answer(answerAsk(sender.url, message));
    // The button on a page can only stop.
    if (!from("popup.html") && !from("settings.html")) return void (message.ask === "stop" && stop());
    if (!Object.hasOwn(OF_PERSON, message.ask)) return;
    Promise.resolve(OF_PERSON[message.ask](message)).then(result => answer(result ?? {}), failure => answer({problem: failure.message}));
    return true;
});

chrome.alarms.create(AGAIN, {periodInMinutes: 0.5});
chrome.alarms.onAlarm.addListener(({name}) => name === AGAIN && connect());
chrome.runtime.onStartup.addListener(connect);
chrome.runtime.onInstalled.addListener(connect);
connect();
