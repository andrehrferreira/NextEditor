// Keys as an agent writes them: "Enter", "ctrl+a", "Tab Tab Enter".
import {Refusal} from "./tabs.js";

const NAMED = {
    enter: ["Enter", 13, "\r"], tab: ["Tab", 9], escape: ["Escape", 27], esc: ["Escape", 27], backspace: ["Backspace", 8], delete: ["Delete", 46], space: [" ", 32, " ", "Space"], home: ["Home", 36], end: ["End", 35],
    pageup: ["PageUp", 33], pagedown: ["PageDown", 34], arrowleft: ["ArrowLeft", 37], arrowup: ["ArrowUp", 38], arrowright: ["ArrowRight", 39], arrowdown: ["ArrowDown", 40], left: ["ArrowLeft", 37], up: ["ArrowUp", 38], right: ["ArrowRight", 39], down: ["ArrowDown", 40], insert: ["Insert", 45],
    ...Object.fromEntries(Array.from({length: 12}, (_, i) => [`f${i + 1}`, [`F${i + 1}`, 112 + i]])),
};
const BITS = {alt: 1, ctrl: 2, control: 2, meta: 4, shift: 8};
const COMMANDS = {a: "selectAll", z: "undo", y: "redo"};

export function readKeys(text) {
    if (typeof text !== "string" || !text.trim()) throw new Refusal("key is missing, such as Enter or ctrl+a");
    return text.trim().split(/\s+/).slice(0, 50).map(each => {
        const parts = each === "+" ? ["+"] : each.split("+"), last = parts.pop();
        const bits = parts.reduce((sum, name) => {
            if (!BITS[name.toLowerCase()]) throw new Refusal(`${name} is not ctrl, shift, alt or meta`);
            return sum | BITS[name.toLowerCase()];
        }, 0);
        const modifiers = {ctrl: !!(bits & 6), shift: !!(bits & 8), alt: !!(bits & 1)};
        const named = NAMED[last.toLowerCase()];
        if (!named && [...last].length !== 1) throw new Refusal(`There is no key ${last.slice(0, 20)}`);
        const [key, code, written, name] = named ?? [modifiers.shift ? last.toUpperCase() : last, last.toUpperCase().charCodeAt(0), last];
        // The clipboard is of the person.
        if ((modifiers.ctrl && /^[cvx]$/i.test(key)) || (key === "Insert" && (modifiers.ctrl || modifiers.shift)) || (key === "Delete" && modifiers.shift)) throw new Refusal("The clipboard belongs to the person. Read the page, and use type");
        return {said: each, key, code, bits, modifiers, text: modifiers.ctrl || modifiers.alt ? "" : written && !named && modifiers.shift ? written.toUpperCase() : written ?? "", name: name ?? (named ? key : /[a-z]/i.test(last) ? `Key${last.toUpperCase()}` : /\d/.test(last) ? `Digit${last}` : ""), command: modifiers.ctrl ? COMMANDS[key.toLowerCase()] : undefined};
    });
}

export async function pressKey(page, {key, code, bits, text, name, command}) {
    const common = {key, code: name, windowsVirtualKeyCode: code, modifiers: bits};
    await page.send("Input.dispatchKeyEvent", {type: text ? "keyDown" : "rawKeyDown", ...common, ...(text ? {text, unmodifiedText: text} : {}), ...(command ? {commands: [command]} : {})});
    await page.send("Input.dispatchKeyEvent", {type: "keyUp", ...common});
}
