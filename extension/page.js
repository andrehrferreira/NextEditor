// Runs in each frame of a page, apart from the scripts of the page, which cannot see or call it.
// Only the extension calls it. It never gives out the value of a secret field.
globalThis.nextPage ??= (() => {
    const kLongestName = 100, kLongestValue = 80, kFound = 12;
    const kSecretKinds = /(^|\s)(current-password|new-password|one-time-code|cc-[a-z-]+)(\s|$)/i;
    const kRoles = {A: "link", BUTTON: "button", SELECT: "combobox", TEXTAREA: "textbox", SUMMARY: "button", IMG: "image", NAV: "navigation", MAIN: "main", FORM: "form", TABLE: "table", TR: "row", LI: "item", DIALOG: "dialog", IFRAME: "frame", VIDEO: "video", LABEL: "label"};
    const kInputs = {checkbox: "checkbox", radio: "radio", button: "button", submit: "button", reset: "button", image: "button", range: "slider", file: "file", search: "searchbox", hidden: ""};
    const kControls = new Set(["link", "button", "combobox", "textbox", "searchbox", "checkbox", "radio", "slider", "file", "switch", "tab", "menuitem", "menuitemcheckbox", "menuitemradio", "option", "spinbutton", "treeitem"]);
    const kButtons = new Set(["button", "menuitem", "menuitemcheckbox", "menuitemradio", "tab", "switch"]);
    const kGroups = new Set(["navigation", "main", "form", "table", "row", "item", "dialog", "list", "alert", "alertdialog", "menu", "article"]);

    const kShortestSecret = 4, kLongSecret = 8, kLongestLabel = 200;
    /// A long row of letters and digits, such as a key has.
    const kRow = /(?<![\w/.-])(?=[\w+/=-]*\d)(?=[\w+/=-]*[a-z])[\w+/=-]{16,}(?![\w/])/gi;

    const refs = new Map(), numbers = new WeakMap(), secrets = new WeakSet(), covered = new Map();
    /// What secret fields had in them, and the keys that the page shows as text. Neither goes out of here.
    const known = new Set();
    let next = 1, border = null;

    /// A text without the secrets in it. A short one, such as 1234, is one only as a whole word.
    const clean = text => {
        let left = nextSecrets.hide(text);
        for (const secret of known) {
            if (!left.includes(secret)) continue;
            left = left.split(secret).reduce((all, part) => all + (secret.length < kLongSecret && (/\w$/.test(all) || /^\w/.test(part)) ? secret : nextSecrets.HIDDEN) + part);
        }
        return left;
    };
    const short = (text, longest = kLongestName) => {
        const line = clean(text ?? "").replace(/\s+/g, " ").trim();
        return line.length > longest ? `${line.slice(0, longest)}…` : line;
    };
    const plain = text => (text ?? "").normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase();
    const shadowOf = element => element.shadowRoot ?? globalThis.chrome?.dom?.openOrClosedShadowRoot?.(element) ?? null;
    const parentOf = element => element.assignedSlot ?? element.parentElement ?? (element.getRootNode() instanceof ShadowRoot ? element.getRootNode().host : null);
    const childrenOf = element => {
        if (element.tagName === "SLOT" && element.assignedNodes().length) return element.assignedNodes();
        return (shadowOf(element) ?? element).childNodes;
    };
    const isShown = element => element.checkVisibility({opacityProperty: true, visibilityProperty: true, contentVisibilityAuto: true});

    function* everyElement(root = document) {
        for (const element of root.querySelectorAll("*")) {
            yield element;
            const shadow = shadowOf(element);
            if (shadow) yield* everyElement(shadow);
        }
    }

    const roleOf = element => element.getAttribute("role")?.trim().split(/\s+/)[0].toLowerCase() || (element.tagName === "INPUT" ? kInputs[element.type] ?? "textbox" : element.tagName === "A" && !element.hasAttribute("href") ? "" : element.isContentEditable && !element.parentElement?.isContentEditable ? "textbox" : kRoles[element.tagName] ?? "");
    const isField = element => /^(INPUT|TEXTAREA|SELECT)$/.test(element.tagName) ? !/^(button|submit|reset|image)$/.test(element.type) : element.isContentEditable || /^(textbox|searchbox|combobox|spinbutton)$/.test(roleOf(element));

    /// The text of a label without what is in the fields inside of it.
    const wordsOf = node => node.nodeType === Node.TEXT_NODE ? node.data : node.nodeType !== Node.ELEMENT_NODE || /^(SELECT|TEXTAREA|SCRIPT|STYLE)$/.test(node.tagName) ? "" : [...node.childNodes].map(wordsOf).join(" ");
    const labelOf = element => {
        const root = element.getRootNode();
        const by = element.getAttribute("aria-labelledby")?.split(/\s+/).map(id => root.getElementById?.(id)?.innerText ?? "").join(" ");
        return by?.trim() || element.getAttribute("aria-label") || [...(element.labels ?? [])].map(label => wordsOf(label)).join(" ") || "";
    };

    /// A field that was one once stays one: pages have a button that shows the password.
    function isSecret(element) {
        if (!isField(element) || /^(checkbox|radio|range|color|file)$/.test(element.type)) return false;
        const remember = () => element.value?.length >= kShortestSecret && known.add(element.value);
        if (secrets.has(element)) return remember(), true;
        const names = [element.name, element.id, element.getAttribute("placeholder"), labelOf(element), element.getAttribute("data-testid")];
        const is = element.type === "password" || kSecretKinds.test(element.getAttribute("autocomplete") ?? "") || (element.tagName !== "SELECT" && nextSecrets.isField(names, element.tagName === "INPUT")) || /disc|circle|square/.test(getComputedStyle(element).webkitTextSecurity ?? "");
        if (is) secrets.add(element), remember();
        return is;
    }

    /// Learns the secrets of the page before any of it is read or shown: also a key beside words such as "API key", in text.
    function lookForSecrets() {
        for (const element of everyElement()) {
            if (/^(SCRIPT|STYLE|NOSCRIPT|TEMPLATE)$/.test(element.tagName) || isSecret(element)) continue;
            for (const {nodeType, data} of element.childNodes) {
                const rows = nodeType === Node.TEXT_NODE && data.match(kRow);
                if (!rows) continue;
                let around = element;
                for (let i = 0; i < 2 && around.parentElement && around.parentElement.textContent.length <= kLongestLabel; ++i) around = around.parentElement;
                const words = rows.reduce((text, row) => text.replaceAll(row, " "), around.textContent.slice(0, 2 * kLongestLabel));
                if (nextSecrets.isName(words)) rows.forEach(row => known.add(row));
            }
        }
    }

    function nameOf(element) {
        const own = labelOf(element) || element.getAttribute("alt") || element.getAttribute("placeholder");
        if (own) return short(own);
        if (element.tagName === "INPUT" && /^(button|submit|reset)$/.test(element.type)) return short(element.value || (element.type === "submit" ? "Submit" : element.type === "reset" ? "Reset" : ""));
        if (!isField(element) && !/^(IFRAME|IMG|VIDEO)$/.test(element.tagName)) {
            const text = short(element.innerText);
            if (text) return text;
        }
        const inside = element.querySelector?.("[aria-label], [alt], title");
        return short(element.getAttribute("title") || inside?.getAttribute("aria-label") || inside?.getAttribute("alt") || inside?.textContent || element.getAttribute("name") || "");
    }

    function refOf(element) {
        let number = numbers.get(element);
        if (!number) numbers.set(element, number = next++), refs.set(number, new WeakRef(element));
        return number;
    }

    /// Its state, in the words of the tree.
    function stateOf(element) {
        const state = [];
        if (isSecret(element)) state.push("(secret: only the person fills it)");
        else if (isField(element)) {
            if (/^(checkbox|radio)$/.test(element.type)) state.push(element.checked ? "on" : "off");
            else if (element.tagName === "SELECT") state.push(`= ${JSON.stringify(short(element.selectedOptions[0]?.text, kLongestValue))}`);
            else if (element.type === "file") state.push(`${element.files.length} files`);
            else if (element.value ?? element.innerText) state.push(`= ${JSON.stringify(short(element.value ?? element.innerText, kLongestValue))}`);
        }
        if (element.disabled || element.getAttribute("aria-disabled") === "true") state.push("disabled");
        for (const [attribute, on] of [["aria-expanded", "open"], ["aria-checked", "on"], ["aria-selected", "selected"], ["aria-pressed", "pressed"]]) if (element.getAttribute(attribute) === "true") state.push(on);
        return state.join(" ");
    }

    const lineOf = (element, prefix) => {
        const role = roleOf(element);
        return `${prefix}${refOf(element)} ${role || element.tagName.toLowerCase()} ${JSON.stringify(nameOf(element))} ${stateOf(element)}`.trimEnd();
    };

    /// The page as a tree of what can be read and used. `first` is the first number of a ref, so that one of another page is never of use here.
    function tree({controls, first, prefix}) {
        next = Math.max(next, first);
        lookForSecrets();
        const lines = [];
        const visit = (node, depth, isInside) => {
            if (node.nodeType === Node.TEXT_NODE) {
                const text = short(node.data, 400);
                if (text && !isInside && !controls) lines.push(" ".repeat(depth) + text);
                return;
            }
            if (node.nodeType !== Node.ELEMENT_NODE || node === border || /^(SCRIPT|STYLE|NOSCRIPT|TEMPLATE|HEAD)$/.test(node.tagName)) return;
            if (!isShown(node) && getComputedStyle(node).display !== "contents") return;
            const role = roleOf(node), heading = /^H([1-6])$/.exec(node.tagName);
            let inner = isInside, deeper = depth;
            if (node.tagName === "IFRAME") return void lines.push(`${" ".repeat(depth)}frame ${JSON.stringify(short(node.title || node.name))}`);
            if (kControls.has(role)) lines.push(" ".repeat(depth) + lineOf(node, prefix)), inner = true, deeper++;
            else if (controls) deeper = depth;
            else if (heading && !isInside) lines.push(`${" ".repeat(depth)}${"#".repeat(Number(heading[1]))} ${short(node.innerText, 200)}`), inner = true;
            else if (node.tagName === "IMG" && nameOf(node) && !isInside) lines.push(`${" ".repeat(depth)}image ${JSON.stringify(nameOf(node))}`);
            else if (kGroups.has(role) && !isInside && role !== "item") lines.push(`${" ".repeat(depth)}${role}${node.getAttribute("aria-label") ? ` ${JSON.stringify(short(node.getAttribute("aria-label")))}` : ""}`), deeper++;
            else if (node.tagName === "LABEL" && node.control) inner = true; // it is the name of its field
            if (isField(node)) return; // its text is its value
            for (const child of childrenOf(node)) visit(child, Math.min(deeper, 12), inner);
        };
        if (document.body) visit(document.body, 0, false);
        return {lines, next};
    }

    function find({query, first, prefix}) {
        next = Math.max(next, first);
        lookForSecrets();
        const words = plain(query).split(/[^\p{L}\p{N}]+/u).filter(Boolean), found = [];
        for (const element of everyElement()) {
            const role = roleOf(element), isControl = kControls.has(role);
            if (element === border || !isShown(element) || (!isControl && element.childElementCount > 3)) continue;
            const text = plain(`${role} ${isControl ? nameOf(element) : `${short(element.innerText, 200)} ${element.getAttribute("aria-label") ?? ""}`} ${element.id} ${element.getAttribute("name") ?? ""} ${element.getAttribute("title") ?? ""}`);
            const hits = words.filter(word => text.includes(word)).length;
            if (hits) found.push({element, score: hits / words.length + (isControl ? 0.3 : 0) - Math.min(text.length, 300) / 1000});
        }
        found.sort((left, right) => right.score - left.score);
        const best = found.filter(each => each.score > found[0].score - 0.6 && !found.some(other => other !== each && other.score >= each.score && other.element.contains(each.element))).slice(0, kFound);
        return {lines: best.map(each => lineOf(each.element, prefix)), scores: best.map(each => each.score), next};
    }

    function text() {
        lookForSecrets();
        const parts = [...document.querySelectorAll("main, article, [role=main]")].filter(isShown), outer = parts.filter(part => !parts.some(other => other !== part && other.contains(part)));
        const said = outer.map(part => part.innerText).join("\n");
        return clean(said.length > 200 ? said : document.body?.innerText ?? "").replace(/[ \t]+/g, " ").replace(/\n\s*\n+/g, "\n").trim();
    }

    // ─── What a click or a key meets ─────────────────────────────────────────

    /// The thing that a click on this element uses.
    function targetOf(element) {
        for (let each = element; each; each = parentOf(each)) {
            if (each.tagName === "LABEL" && each.control) return each.control;
            if (kControls.has(roleOf(each)) || isField(each) || each.hasAttribute("onclick")) return each;
        }
        return element;
    }

    function describe(element) {
        const role = roleOf(element), form = element.form ?? element.closest?.("form"), kind = element.type;
        const isSearch = each => role === "searchbox" || (role === "combobox" && !element.isContentEditable) || each?.getAttribute("role") === "search" || !!each?.closest?.("[role=search], search") || /search|busca|pesquis|buscar/.test(plain(`${element.name ?? ""} ${element.id} ${element.getAttribute("placeholder") ?? ""} ${element.getAttribute("aria-label") ?? ""} ${element.getAttribute("enterkeyhint") ?? ""}`)) || element.name === "q";
        return {
            role: role || element.tagName.toLowerCase(), name: nameOf(element), isSecret: isSecret(element), isField: isField(element), isCheck: /^(checkbox|radio)$/.test(kind) || role === "checkbox" || role === "switch",
            isButton: kButtons.has(role), isLink: role === "link" && !!element.href && !/^(javascript:|#)/.test(element.getAttribute("href") ?? ""), isControl: kControls.has(role),
            isSubmit: !!form && (kind === "submit" || kind === "image"), isMultiline: element.tagName === "TEXTAREA" || element.isContentEditable, isSearch: isField(element) && isSearch(form),
            isFile: kind === "file", isSelect: element.tagName === "SELECT", isDisabled: !!element.disabled,
            form: form && {isPost: form.method === "post", isSearch: isSearch(form) || form.getAttribute("role") === "search"},
        };
    }

    const byRef = ref => {
        const element = refs.get(ref)?.deref();
        return element?.isConnected ? element : null;
    };

    function hit(x, y) {
        let element = null;
        for (let root = document; root;) {
            const inside = root.elementFromPoint(x, y);
            if (!inside || inside === element) break;
            element = inside;
            root = shadowOf(element);
        }
        return element;
    }

    /// What is at a point of this frame. A frame inside of it is given by its place in the list of the page.
    function at({x, y}) {
        const element = hit(x, y);
        if (!element) return null;
        if (/^I?FRAME$/.test(element.tagName)) return {frame: frameNumber(element)};
        return describe(targetOf(element));
    }

    /// Brings the thing of a ref into view, when it does not have to be still. Gives its middle, or the first point of it that nothing covers.
    async function locate({ref, isStill}) {
        const element = byRef(ref);
        if (!element) return null;
        if (!isStill) element.scrollIntoView({block: "center", inline: "center", behavior: "instant"});
        await new Promise(done => setTimeout(done, 30));
        const box = element.getBoundingClientRect(), own = targetOf(element);
        const left = Math.max(box.left, 0), right = Math.min(box.right, innerWidth), top = Math.max(box.top, 0), bottom = Math.min(box.bottom, innerHeight);
        const target = {...describe(own), box: {x: box.x, y: box.y, width: box.width, height: box.height}};
        if (right <= left || bottom <= top) return {...target, isOut: true};
        const isIts = other => {
            for (let each = other; each; each = parentOf(each)) if (each === element || each === own) return true;
            return !!other && targetOf(other) === own;
        };
        let above = null;
        for (const [across, down] of [[0.5, 0.5], [0.15, 0.5], [0.85, 0.5], [0.5, 0.15], [0.5, 0.85]]) {
            const x = left + (right - left) * across, y = top + (bottom - top) * down, met = hit(x, y);
            if (isIts(met)) return {...target, x, y};
            above ??= met;
        }
        return {...target, x: (left + right) / 2, y: (top + bottom) / 2, above: above ? `${roleOf(above) || above.tagName.toLowerCase()} ${JSON.stringify(nameOf(targetOf(above)))}` : "nothing"};
    }

    function focused() {
        let element = document.activeElement;
        while (element && shadowOf(element)?.activeElement) element = shadowOf(element).activeElement;
        if (!document.hasFocus() || /^I?FRAME$/.test(element?.tagName ?? "")) return null;
        return element && element !== document.body ? describe(element) : {role: "page", name: "", isPage: true};
    }

    // ─── Filling ─────────────────────────────────────────────────────────────

    /// Fills what is not typed. For a field of text it takes the focus with all of its text selected, and the extension types.
    function fill({ref, value}) {
        const element = targetOf(byRef(ref) ?? document.documentElement);
        if (element === document.documentElement) return {problem: "That ref is not on the page any more. Read it again"};
        if (isSecret(element)) return {problem: "It is a secret field, which only the person fills"};
        if (element.disabled || element.readOnly) return {problem: "The field is disabled"};
        const tell = () => ["input", "change"].forEach(name => element.dispatchEvent(new Event(name, {bubbles: true, composed: true})));
        if (element.tagName === "SELECT") {
            const wanted = plain(value).trim(), options = [...element.options];
            const option = options.find(each => plain(each.text).trim() === wanted || each.value === value) ?? options.find(each => wanted && plain(each.text).includes(wanted));
            if (!option) return {problem: "It has no such option", options: options.slice(0, 30).map(each => short(each.text, 40))};
            element.value = option.value;
            tell();
            return {isDone: true};
        }
        if (/^(checkbox|radio)$/.test(element.type)) return {click: element.checked !== /^(true|on|yes|1|checked)$/i.test(value)};
        if (/^(date|time|datetime-local|month|week|color|range)$/.test(element.type)) {
            Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value").set.call(element, value);
            tell();
            return element.value === value ? {isDone: true} : {problem: `It took ${JSON.stringify(element.value)}. A date is 2026-01-31, a time 13:30`};
        }
        if (!isField(element)) return {problem: "It is not a field"};
        element.focus();
        if (element.select) element.select();
        else getSelection().selectAllChildren(element);
        return {type: true};
    }

    function upload({ref, files}) {
        const element = targetOf(byRef(ref) ?? document.documentElement);
        const list = new DataTransfer();
        for (const {name, type, data} of files) list.items.add(new File([Uint8Array.from(atob(data), letter => letter.charCodeAt(0))], name, {type}));
        if (element.type !== "file") return {problem: "It is not a field for files"};
        if (list.items.length > 1 && !element.multiple) return {problem: "It takes one file"};
        element.files = list.files;
        ["input", "change"].forEach(name => element.dispatchEvent(new Event(name, {bubbles: true, composed: true})));
        return {isDone: true};
    }

    // ─── Frames, pictures and the border ─────────────────────────────────────

    /// The place of a frame in the list of its page is known on both sides of it, also between two sites.
    const placeIn = (list, wanted) => {
        for (let i = 0; i < list.length; ++i) if (list[i] === wanted) return i;
        return -1;
    };
    const frameNumber = element => placeIn(window.frames, element.contentWindow);

    function place() {
        lookForSecrets(); // each tool asks for the places first, so a field is known before a button of the page makes text of it
        const boxes = {};
        for (const element of everyElement()) {
            if (!/^I?FRAME$/.test(element.tagName)) continue;
            const box = element.getBoundingClientRect(), style = getComputedStyle(element);
            boxes[frameNumber(element)] = {x: box.x + parseFloat(style.borderLeftWidth) + parseFloat(style.paddingLeft), y: box.y + parseFloat(style.borderTopWidth) + parseFloat(style.paddingTop)};
        }
        return {number: window === top ? -1 : placeIn(parent.frames, window), boxes, origin: origin, width: innerWidth, height: innerHeight};
    }

    /// Before a picture: nothing of a secret field shows, and nothing at all of a frame whose site is closed. `open` are the
    /// numbers of the frames that may be seen: one that nobody could look into is hidden too. `isOff` puts it all back.
    function cover({isOff, isAll, open}) {
        if (isOff) {
            for (const [element, style] of covered) style === null ? element.removeAttribute("style") : element.setAttribute("style", style);
            covered.clear();
            return;
        }
        const hide = (element, rules) => {
            if (covered.has(element)) return;
            covered.set(element, element.getAttribute("style"));
            for (const [name, value] of Object.entries({transition: "none", animation: "none", ...rules})) element.style.setProperty(name, value, "important");
        };
        if (isAll) return hide(document.documentElement, {visibility: "hidden", opacity: "0"});
        const hidden = {color: "transparent", "-webkit-text-fill-color": "transparent", "text-shadow": "none", "caret-color": "transparent", background: "#555", filter: "none"};
        const hasSecretText = element => [...element.childNodes].some(({nodeType, data}) => nodeType === Node.TEXT_NODE && clean(data) !== data);
        for (const element of everyElement()) {
            if (/^(I?FRAME|OBJECT|EMBED)$/.test(element.tagName) && !open.includes(frameNumber(element))) hide(element, {visibility: "hidden"});
            if (isSecret(element) || (isField(element) && element.value && clean(element.value) !== element.value) || hasSecretText(element)) hide(element, hidden);
        }
    }

    /// The border of a page where an agent works. `isAside` lets a click through, `isGone` is for a picture.
    function showBorder({isOn, isAside, isGone}) {
        if (window !== top) return;
        if (!isOn) return border?.remove(), void (border = null);
        if (!border?.isConnected) {
            border = document.createElement("div");
            const inside = border.attachShadow({mode: "closed"});
            const sheet = new CSSStyleSheet();
            sheet.replaceSync(`.edge{position:fixed;inset:0;border:3px solid #7c5cff;box-shadow:inset 0 0 18px #7c5cff88;pointer-events:none}
                button{position:fixed;left:50%;bottom:18px;transform:translateX(-50%);font:600 14px system-ui;color:#fff;background:#2b2440;border:1px solid #7c5cff;border-radius:18px;padding:8px 18px;cursor:pointer;pointer-events:auto}
                button:hover{background:#c0392b}`);
            inside.adoptedStyleSheets = [sheet];
            const edge = document.createElement("div"), stop = document.createElement("button");
            edge.className = "edge";
            stop.textContent = "NextEditor works here  ■ Stop";
            stop.addEventListener("click", event => event.isTrusted && chrome.runtime.sendMessage({ask: "stop"}));
            inside.append(edge, stop);
            document.documentElement.append(border);
        }
        const rules = {all: "initial", position: "fixed", inset: "0", width: "100%", height: "100%", margin: "0", padding: "0", border: "0", background: "transparent", "pointer-events": "none", "z-index": "2147483647", display: isAside || isGone ? "none" : "block"};
        border.style.cssText = Object.entries(rules).map(([name, value]) => `${name}:${value}!important`).join(";");
    }

    const hasSecret = () => [...everyElement()].some(element => isSecret(element) && element.value);

    return {tree, find, text, at, locate, focused, fill, upload, place, cover, showBorder, hasSecret, has: ({text: wanted}) => plain(clean(document.body?.innerText ?? "")).includes(plain(wanted)), hasRef: ({ref}) => !!byRef(ref)};
})();
