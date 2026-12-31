// Joins the bridge, the calls of the agents and the pages of the extension.
import {answerAsk, askPerson, forgetHours} from "./ask.js";
import {change, keepStopped, note, rules, state} from "./store.js";
import {CLOSED, addressForLog, hostFrom, plainHost} from "./guard.js";
import {Refusal, isWorking, leaveTab, ourTabs, releaseAll, takeDownload, takeTab, watch} from "./tabs.js";
import {framed} from "./frame.js";
import {TOOLS, forget} from "./tools.js";

const BRIDGE = "com.nexteditor.browser", AGAIN = "bridge";
const STOPPED = "The person pressed Stop. Nothing works in the browser until they let it work again, in the extension. Do not look for another way: ask them";
const LOADER = chrome.runtime.getURL("popup.html");
const CHANGED = "The files of the extension changed on this computer, as after an update of the editor. Nothing works in the browser until the person presses “Load the new files”. Only they do it, so tell them where it is: in Chrome, on the page that opened by itself, "
    + `or with a click on the icon of NextEditor in the bar of Chrome (behind the piece of a puzzle when it is not seen), or at the address ${LOADER}. A reload in chrome://extensions does not count`;
const calls = new Map(), LATE = 5; // seconds after a call in which a page can still begin what it was asked for
let lastWork = 0;
let port = null, isConnected = false, problem = "";
/// A number for the files of the extension as they are on the disk, from the bridge, and if it is another one than the person agreed to.
let files = "", isChanged = false, compared = Promise.resolve();

// ─── The bridge ─────────────────────────────────────────────────────────────

function connect() {
    if (port) return;
    port = chrome.runtime.connectNative(BRIDGE);
    setConnected(false); // Chrome gives a port also when no bridge is behind it, and says that only later
    port.onMessage.addListener(take);
    port.onDisconnect.addListener(() => {
        problem = chrome.runtime.lastError?.message ?? "The bridge ended";
        port = null;
        stopCalls("The bridge to the editor ended");
        setConnected(false);
    });
}

function setConnected(is) {
    isConnected = is;
    chrome.storage.session.set({isConnected, problem}); // tells the window of the extension, which can be open
    showIcon();
}

function take(message) {
    if (!isConnected) setConnected(true);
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
        else await chrome.storage.local.remove("offeredFiles");
        showIcon();
        await offer().catch(() => {});
    });
}

/// Opens the page with "Load the new files" in front, once for each change of the files, and not while it is stopped.
async function offer() {
    const {offeredFiles} = await chrome.storage.local.get({offeredFiles: ""});
    if (!isChanged || !files || offeredFiles === files || (await state()).isStopped) return;
    const [open] = await chrome.runtime.getContexts({contextTypes: ["TAB"], documentUrls: [LOADER]});
    if (open) {
        await chrome.tabs.update(open.tabId, {active: true});
        await chrome.windows.update(open.windowId, {focused: true});
    } else {
        const last = await chrome.windows.getLastFocused({windowTypes: ["normal"]}).catch(() => null);
        if (last?.type === "normal" && !last.incognito) {
            await chrome.tabs.create({windowId: last.id, url: LOADER, active: true});
            await chrome.windows.update(last.id, {focused: true});
        } else {
            await chrome.windows.create({url: LOADER, focused: true});
        }
    }
    await chrome.storage.local.set({offeredFiles: files});
}

/// The person loaded the extension again in chrome://extensions, which closed the page and is no yes: they see it once more.
function offerAgain() {
    compared = compared.then(() => chrome.storage.local.remove("offeredFiles").then(offer).catch(() => {}));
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
        answer = {result: await tool(call, request.parameters ?? {}).finally(() => lastWork = Date.now())};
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
    forgetHours();
    releaseAll();
    await keepStopped(true);
    stopCalls(STOPPED), releaseAll(); // what came meanwhile
    note("The person", "stop", "");
    showIcon();
}

chrome.debugger.onDetach.addListener(({tabId}, reason) => {
    if (reason === "canceled_by_user") stop();
    else forget(tabId);
});

async function showIcon() {
    const {isStopped} = await state();
    await chrome.action.setBadgeText({text: isStopped ? "■" : isChanged ? "new" : calls.size ? "•••" : isConnected ? "" : "!"});
    await chrome.action.setBadgeBackgroundColor({color: isStopped || isChanged || !isConnected ? "#c0392b" : "#7c5cff"});
}

// ─── Downloads ──────────────────────────────────────────────────────────────

/// A download is written in the log while a call of an agent works and shortly after, because Chrome does not say here which tab began it, and
/// later only when the debugger saw that one of our tabs did: it does not see the frames of other sites. All others are of the person.
chrome.downloads.onDeterminingFilename.addListener(async (item, suggest) => {
    suggest();
    const isAtWork = calls.size > 0 || Date.now() < lastWork + LATE * 1000, addresses = [item.url, item.finalUrl];
    let session = takeDownload(addresses);
    for (let i = 0; i < 6 && !session && (isAtWork || isWorking()); ++i) await new Promise(done => setTimeout(done, 50)), session = takeDownload(addresses);
    if (!session && !isAtWork) return;
    note([...calls.values()][0]?.who ?? "an agent", "download", addressForLog(item.finalUrl || item.url));
    session?.said.push({text: `A download began: ${item.filename.slice(0, 200)}`, page: ""});
});

/// A page that an agent uses opens a tab: it belongs to the same work.
chrome.tabs.onCreated.addListener(async tab => {
    if (!tab.openerTabId || !calls.size || !(await ourTabs()).some(each => each.id === tab.openerTabId)) return;
    if ((await chrome.windows.get(tab.windowId)).type === "normal") await takeTab(tab).then(() => watch(tab)).catch(() => {}); // it can be gone already
});

// ─── The pages of the extension ─────────────────────────────────────────────

const LISTS = ["closed", "local", "scripts"];
const OF_PERSON = {
    async state() {
        const [tab] = await chrome.tabs.query({active: true, lastFocusedWindow: true});
        const now = await state(), known = await rules();
        return {isConnected, problem, isStopped: now.isStopped, isChanged, isWorking: calls.size > 0, rules: known, always: CLOSED, tab: tab && {id: tab.id, host: hostFrom(tab.url ?? ""), isOurs: now.groups.includes(tab.groupId)}};
    },
    log: async () => (await chrome.storage.local.get({log: []})).log.toReversed(),
    clearLog: () => chrome.storage.local.set({log: []}),
    stop,
    async goOn() {
        await keepStopped(false);
        connect();
        compared = compared.then(() => offer().catch(() => {}));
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
chrome.runtime.onInstalled.addListener(({reason}) => {
    connect();
    if (reason === "update") offerAgain();
});
connect();
