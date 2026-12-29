// Files for a page: their parts, which arrive before the step that gives them, and the window for files that a page wants to open.
import {closedFor, isKeyFile} from "./guard.js";
import {rules} from "./store.js";
import {Refusal, ourTabs} from "./tabs.js";

const LARGEST = 100 << 20, KEPT = 600, OPENS = 3000, LATE = 5500, BORDER = 40; // KEPT in seconds, OPENS and LATE in milliseconds
const NOT_FOUND = "Look at the page again: a menu or a box may have opened, with the button or the field in it. browser_read with find and the query \"file\" lists the fields for files, also the hidden ones";
/// What has arrived, by process and key, and for each tab the fields that wanted files, and the time that ends the watch.
const arrived = new Map(), choosers = new Map(), ends = new Map();
const pause = ms => new Promise(done => setTimeout(done, ms));
const bytesOf = data => Math.floor(data.length * 3 / 4) - (data.endsWith("==") ? 2 : data.endsWith("=") ? 1 : 0);

// ─── The parts of a file ────────────────────────────────────────────────────

const nameOf = (call, key) => `${call.process} ${key}`;

function drop(name) {
    clearTimeout(arrived.get(name)?.timer);
    arrived.delete(name);
}

/// Keeps a part of a file until a step gives the file to a page. Each part ends at a whole byte.
export function takePart(call, {key, path, index, data}) {
    const name = nameOf(call, key), file = index === 0 ? {parts: [], size: 0, end: "", isKey: false} : arrived.get(name);
    if (typeof key !== "string" || typeof path !== "string" || typeof data !== "string" || !file || index !== file.parts.length) throw new Refusal("The parts of a file did not arrive in order. Ask again");
    const held = [...arrived.values()].reduce((sum, each) => sum + each.size, 0);
    if (held + bytesOf(data) > 2 * LARGEST) throw new Refusal("Too many files wait to be given to a page. Ask again in some minutes");
    const text = atob(data);
    file.isKey ||= isKeyFile({path, data}) || isKeyFile({path, data: btoa(file.end + text.slice(0, BORDER))});
    file.end = (file.end + text.slice(-BORDER)).slice(-BORDER);
    file.parts.push(data);
    file.size += text.length;
    clearTimeout(file.timer);
    file.timer = setTimeout(() => drop(name), KEPT * 1000);
    arrived.set(name, file);
}

/// The files of a step, each with its parts. What came in the call itself is one part.
export function filesOf(call, step) {
    const given = step.files ?? [];
    if (!Array.isArray(given) || !given.length || given.some(each => typeof each?.path !== "string" || typeof (each.data ?? each.key) !== "string")) throw new Refusal("It needs files, as whole paths");
    const files = given.map(({name, path, type, data, key, size}) => {
        const kept = data === undefined ? arrived.get(nameOf(call, key)) : {parts: [data], size: bytesOf(data), isKey: isKeyFile({path, data})};
        if (!kept || (data === undefined && kept.size !== size)) throw new Refusal(`${name} did not arrive as a whole. Ask again`);
        return {name, path, type, parts: kept.parts, size: kept.size, isKey: kept.isKey || isKeyFile({path, data: ""})};
    });
    const key = files.find(each => each.isKey);
    if (key) throw new Refusal(`${key.name} looks like a file with keys and passwords, which no tool gives to a page. Only the person can do that, in Chrome`);
    if (files.reduce((sum, each) => sum + each.size, 0) > LARGEST) throw new Refusal(`One step gives at most ${LARGEST >> 20} MB to a page`);
    return files;
}

export const forgetFiles = (call, step) => (Array.isArray(step.files) ? step.files : []).forEach(each => each?.key && drop(nameOf(call, each.key)));

// ─── The window for files ───────────────────────────────────────────────────

chrome.debugger.onEvent.addListener(({tabId}, name, parameters) => name === "Page.fileChooserOpened" && choosers.get(tabId)?.push(parameters));

/// From now on a page of this tab opens no window of Windows for files, but says here which field wanted them.
export async function holdChoosers(page) {
    await page.check();
    clearTimeout(ends.get(page.id));
    ends.delete(page.id);
    if (!choosers.has(page.id)) choosers.set(page.id, []);
    await page.send("Page.setInterceptFileChooserDialog", {enabled: true});
}

/// A click counts for 5 seconds in Chrome, and until then a page can still open the window. After that it is for the person again.
export function letChoosersGo({id}) {
    if (!choosers.has(id)) return;
    clearTimeout(ends.get(id));
    ends.set(id, setTimeout(async () => {
        ends.delete(id), choosers.delete(id);
        // Nothing is sent to a tab that is gone, was taken back or went to a closed site: its debugger was let go, and this with it.
        const tab = (await ourTabs()).find(each => each.id === id);
        if (tab && !ends.has(id) && !choosers.has(id) && !closedFor(tab.url || "about:blank", await rules())) chrome.debugger.sendCommand({tabId: id}, "Page.setInterceptFileChooserDialog", {enabled: false}).catch(() => {});
    }, LATE));
}

/// The last window for files that a page wanted to open. It is told once.
export const takeChooser = page => choosers.get(page.id)?.splice(0).at(-1);

async function waitForChooser(page) {
    for (const end = Date.now() + OPENS; Date.now() < end; await page.on(pause(50))) {
        const chooser = takeChooser(page);
        if (chooser) return chooser;
    }
    return null;
}

/// Tells page.js which field wanted files, also one that is in no document. Gives the frame that has it.
async function frameOfChooser(page, {backendNodeId, frameId}) {
    const world = page.session.worlds.get(frameId);
    if (!backendNodeId || !world) return null;
    const {object} = await page.send("DOM.resolveNode", {backendNodeId, executionContextId: world});
    await page.send("Runtime.callFunctionOn", {objectId: object.objectId, functionDeclaration: "function() { nextPage.choose(this); }"});
    for (const frame of await page.frames()) if (!frame.isClosed && await page.inFrame(frame.id, "fileField", {isChosen: true})) return frame;
    return null;
}

// ─── Giving ─────────────────────────────────────────────────────────────────

const checkField = (field, files) => {
    if (field.isDisabled) throw new Refusal("The field for files is disabled. The page may want something else first");
    if (files.length > 1 && !field.isMultiple) throw new Refusal("It takes one file. Give them one by one, each with its own step");
};

/// Finds where the files of a step go: a field for files, or something that has to be pressed or dropped on. Its `site` is that of its frame.
export async function findPlace(page, {frame, ref}, files) {
    const frames = await page.frames(), known = frames.find(each => each.id === frame);
    if (!known || known.isClosed) throw new Refusal("The frame of that ref is closed or gone");
    const place = await page.inFrame(frame, "fileField", {ref, prefix: frame ? `${frame}.` : ""});
    if (!place) throw new Refusal("That ref is not on the page any more. Read it again");
    if (place.several) {
        const problem = new Refusal("There is more than one field for files in it. Give the ref of one of them");
        problem.said = place.several.join("\n");
        throw problem;
    }
    if (place.isField) checkField(place, files);
    // The debugger holds the window back only in the frames that Chrome keeps together with the page.
    const isNear = each => !!each && (!each.id || (each.site === frames[0].site && isNear(frames.find(other => other.id === each.parent))));
    return {...place, frame, ref, site: known.site, isNear: isNear(known)};
}

/// Sends the files into a frame in parts, and lets page.js do `how` with them.
async function give(page, frame, how, parameters, files) {
    let index = 0;
    for (const {parts} of files) for (const data of parts) if (await page.inFrame(frame, "takePiece", {index: index++, data}) !== index) throw new Refusal("The page changed while it got the files. Look at it again");
    const done = await page.inFrame(frame, how, {...parameters, files: files.map(({name, type, size, parts}) => ({name, type, size, pieces: parts.length}))});
    if (!done || done.problem) throw new Refusal(done?.problem ?? "The page changed while it got the files. Look at it again");
}

/// Gives the files to the place that was found. `press` clicks on it, and asks the person when the click could do more than this.
export async function giveFiles(page, place, files, press) {
    if (place.isField) return give(page, place.frame, "upload", {ref: place.ref}, files);
    if (place.isNear) {
        takeChooser(page);
        await press();
        const chooser = await waitForChooser(page), frame = chooser && await frameOfChooser(page, chooser);
        if (frame) {
            checkField(await page.inFrame(frame.id, "fileField", {isChosen: true}) ?? {isDisabled: true}, files);
            return give(page, frame.id, "upload", {isChosen: true}, files);
        }
    }
    const why = place.isNear ? "A click on it asked for no file" : "It is in a frame of another site, where it was not clicked, because that can open a window of Windows";
    if (!await page.inFrame(place.frame, "takesDrop", {ref: place.ref})) throw new Refusal(`${why}, and it takes no files that are dropped on it. ${NOT_FOUND}`);
    await give(page, place.frame, "dropFiles", {ref: place.ref}, files);
}
