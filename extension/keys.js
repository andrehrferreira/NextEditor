// Keys as an agent writes them: "Enter", "ctrl+a", "Tab Tab Enter".
import {Refusal} from "./tabs.js";

const NAMED = {
    enter: ["Enter", 13, "\r"], tab: ["Tab", 9], escape: ["Escape", 27], esc: ["Escape", 27], backspace: ["Backspace", 8], delete: ["Delete", 46], space: [" ", 32, " ", "Space"], home: ["Home", 36], end: ["End", 35],
    pageup: ["PageUp", 33], pagedown: ["PageDown", 34], arrowleft: ["ArrowLeft", 37], arrowup: ["ArrowUp", 38], arrowright: ["ArrowRight", 39], arrowdown: ["ArrowDown", 40], left: ["ArrowLeft", 37], up: ["ArrowUp", 38], right: ["ArrowRight", 39], down: ["ArrowDown", 40], insert: ["Insert", 45],
    ...Object.fromEntries(Array.from({length: 12}, (_, i) => [`f${i + 1}`, [`F${i + 1}`, 112 + i]])),
};
const BITS = {alt: 1, ctrl: 2, control: 2, meta: 4, shift: 8};
/// The keys of a keyboard of the USA that give a sign, with the number that pages know them by. The number of the sign itself is that of another key: "." has the one of Delete.
const SIGNS = [[";:", 186, "Semicolon"], ["=+", 187, "Equal"], [",<", 188, "Comma"], ["-_", 189, "Minus"], [".>", 190, "Period"], ["/?", 191, "Slash"], ["`~", 192, "Backquote"], ["[{", 219, "BracketLeft"], ["\\|", 220, "Backslash"], ["]}", 221, "BracketRight"], ["'\"", 222, "Quote"],
    ...[...")!@#$%^&*("].map((sign, i) => [`${i}${sign}`, 48 + i, `Digit${i}`])];
const COMMANDS = {a: "selectAll", z: "undo", y: "redo"};

/// The number and the name of the key that gives a letter, and if it needs shift.
function keyOf(letter) {
    if (/[a-z]/i.test(letter)) return {code: letter.toUpperCase().charCodeAt(0), name: `Key${letter.toUpperCase()}`, isShifted: letter !== letter.toLowerCase()};
    if (letter === " ") return {code: 32, name: "Space", isShifted: false};
    const [signs, code, name] = SIGNS.find(([signs]) => signs.includes(letter)) ?? ["", 0, ""];
    return {code, name, isShifted: signs[1] === letter};
}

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
        const [key, code, written, name] = named ?? [modifiers.shift ? last.toUpperCase() : last, keyOf(last).code, last];
        // The clipboard is of the person.
        if ((modifiers.ctrl && /^[cvx]$/i.test(key)) || (key === "Insert" && (modifiers.ctrl || modifiers.shift)) || (key === "Delete" && modifiers.shift)) throw new Refusal("The clipboard belongs to the person. Read the page, and use type");
        return {said: each, key, code, bits, modifiers, text: modifiers.ctrl || modifiers.alt ? "" : written && !named && modifiers.shift ? written.toUpperCase() : written ?? "", name: name ?? (named ? key : keyOf(last).name), command: modifiers.ctrl ? COMMANDS[key.toLowerCase()] : undefined};
    });
}

export async function pressKey(page, {key, code, bits, text, name, command}) {
    const common = {key, code: name, windowsVirtualKeyCode: code, modifiers: bits};
    await page.send("Input.dispatchKeyEvent", {type: text ? "keyDown" : "rawKeyDown", ...common, ...(text ? {text, unmodifiedText: text} : {}), ...(command ? {commands: [command]} : {})});
    await page.send("Input.dispatchKeyEvent", {type: "keyUp", ...common});
}

/// Presses the key of one letter of a text, as a hand does.
export function pressLetter(page, letter) {
    const {code, name, isShifted} = keyOf(letter);
    return pressKey(page, {key: letter, code, bits: isShifted ? BITS.shift : 0, text: letter, name});
}
