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

    const kShortestSecret = 4, kLongSecret = 8, kLongestLabel = 200, kLongestLook = 60, kLongestNear = 1500, kLongestAround = 8000, kMostChosen = 20, kLongestTag = 60;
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
    const shadowOf = element => element.shadowRoot ?? (element instanceof HTMLElement ? globalThis.chrome?.dom?.openOrClosedShadowRoot?.(element) : null) ?? null; // Chrome takes no picture (svg) here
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

    /// Pages hide the field for files behind a button of their own, and it can be used all the same.
    const isFileField = element => element.tagName === "INPUT" && element.type === "file";
    /// All in an element, also in its own shadow.
    const allIn = element => [...everyElement(element), ...(shadowOf(element) ? everyElement(shadowOf(element)) : [])];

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
        const {value} = element;
        const remember = () => {
            if (!(value?.length >= kShortestSecret)) return;
            known.add(value);
            if (nextSecrets.isCardNumber(value)) known.add(value.replace(/\D/g, "")).add(value.replace(/\D/g, "").replace(/(.{4})(?=.)/g, "$1 ")); // as a page writes it on the picture of a card
        };
        if (secrets.has(element)) return remember(), true;
        const names = [element.name, element.id, element.getAttribute("placeholder"), labelOf(element), element.getAttribute("data-testid")];
        const is = element.type === "password" || kSecretKinds.test(element.getAttribute("autocomplete") ?? "") || (element.tagName !== "SELECT" && nextSecrets.isField(names, element.tagName === "INPUT", value)) || /disc|circle|square/.test(getComputedStyle(element).webkitTextSecurity ?? "");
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
            else if (isFileField(element)) state.push(`${element.files.length} files${element.accept ? `, takes ${short(element.accept, kLongestLook)}` : ""}${isShown(element) ? "" : " (hidden)"}`);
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
            if (!isShown(node) && getComputedStyle(node).display !== "contents") return void [node, ...allIn(node)].filter(isFileField).forEach(field => lines.push(" ".repeat(depth) + lineOf(field, prefix)));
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
            if (element === border || (!isShown(element) && !isFileField(element)) || (!isControl && element.childElementCount > 3)) continue;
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

    /// If the mouse is a hand on it, as on what a script listens to. What is inside of such a thing has it too.
    const hasHand = element => getComputedStyle(element).cursor === "pointer";
    const kMessage = /^\W*(message|mensagem|mensaje|reply|responder|resposta|respuesta|comment|coment)/; // codespell:ignore coment

    /// What a person can know a thing without a name by: a title around it, and the classes and names of it and of its picture.
    function lookOf(element) {
        const icon = element.querySelector?.("svg, img, i, span"), use = element.querySelector?.("use");
        const namesOf = each => ["class", "data-icon", "data-lucide", "data-testid", "href", "xlink:href"].map(name => name.endsWith("href") && each.tagName.toLowerCase() !== "use" ? "" : each.getAttribute(name));
        return short([element.closest("[title]")?.getAttribute("title"), ...[element, icon, use].filter(Boolean).flatMap(namesOf)].filter(Boolean).join(" "), kLongestLook * 2);
    }

    /// The words of a part of the page, blocks apart by "|", without what is written on its controls and in its fields.
    function wordsIn(element, longest) {
        let said = "";
        const visit = node => {
            if (said.length > longest) return;
            if (node.nodeType === Node.TEXT_NODE) return void (said += node.data);
            if (node.nodeType !== Node.ELEMENT_NODE || node === border || /^(SCRIPT|STYLE|NOSCRIPT|TEMPLATE)$/.test(node.tagName) || isField(node) || kControls.has(roleOf(node))) return;
            const {display} = getComputedStyle(node), apart = /^(inline|contents)/.test(display) ? "" : "|";
            if (display !== "contents" && !isShown(node)) return;
            said += apart;
            for (const child of childrenOf(node)) visit(child);
            said += apart;
        };
        visit(element);
        return short(said, longest);
    }

    /// What the page says around a thing, which tells what a button such as "OK" agrees to: the text beside it, the box over the page and the
    /// form that it is in, what is chosen there, and what the page is.
    function aboutOf(element) {
        let near = "", box = null, up = parentOf(element);
        for (let i = 0; i < 8 && up && near.replace(/[^\p{L}\p{N}]/gu, "").length < 12; ++i, up = parentOf(up)) near = wordsIn(up, kLongestNear);
        for (let each = element; each && each !== document.body; each = parentOf(each))
            if (each.tagName === "DIALOG" || /^(alert)?dialog$/.test(roleOf(each)) || (getComputedStyle(each).position === "fixed" && each.innerText?.length <= kLongestNear)) box = each;
        let form = element.form ?? null;
        for (let each = element; each && !form; each = parentOf(each)) if (each.tagName === "FORM") form = each;
        const chosen = [box, form].filter(Boolean).flatMap(each => [...each.querySelectorAll("select, input:checked")]).slice(0, kMostChosen);
        return {
            near, box: box ? wordsIn(box, kLongestAround) : "", form: form ? wordsIn(form, kLongestAround) : "",
            page: [document.title, ...[...document.querySelectorAll("h1")].slice(0, 3).map(each => each.innerText), location.pathname.replace(/[-_/]+/g, " ")].map(each => short(each)).join(" | "),
            chosen: chosen.map(each => short(each.tagName === "SELECT" ? each.selectedOptions[0]?.text : labelOf(each))),
        };
    }

    /// If it belongs to one of the words that a field holds, such as the × of a tag.
    function isOfField(element) {
        const names = each => `${each.getAttribute("class") ?? ""} ${each.getAttribute("part") ?? ""}`;
        for (let i = 0, each = parentOf(element); i < 5 && each && !/^(TR|BODY)$/.test(each.tagName); ++i, each = parentOf(each)) {
            if (each.textContent.length > kLongestTag || !/(^|[\s_-])(chips?|tags?|tokens?|pills?|choices?|multi-?value|select2|tagify|selectize)([\s_-]|$)/i.test(names(each))) continue;
            for (let j = 0, outer = each; j < 3 && outer; ++j, outer = parentOf(outer)) if ([...outer.querySelectorAll("input, textarea, [contenteditable], [role=combobox], [role=textbox]")].some(field => isField(field) && !/^(checkbox|radio|hidden)$/.test(field.type))) return true;
        }
        return false;
    }

    /// The name of a part of the page that is no control: without what is written on the controls inside of it, which it does not press.
    const ownName = element => kControls.has(roleOf(element)) || isField(element) || !element.querySelector?.("a, button, input, select, textarea, [role]") || labelOf(element) ? nameOf(element) : short(wordsIn(element, kLongestLabel).replace(/\|/g, " "));

    /// What Enter in a field presses: the first button of its form, and before that the one that the list of the field has marked.
    function pressedFrom(element) {
        const marked = element.getAttribute("aria-activedescendant"), option = marked && element.getRootNode().getElementById?.(marked);
        const submit = [...(element.form?.elements ?? [])].find(each => (each.type === "submit" || each.type === "image") && !each.matches(":disabled"));
        return {option: option ? describe(option) : null, submit: submit ? describe(submit) : null};
    }

    function describe(element) {
        const role = roleOf(element), form = element.form ?? element.closest?.("form"), kind = element.type;
        const isMultiline = element.tagName === "TEXTAREA" || element.isContentEditable;
        // A box for messages can have the name of whom they go to, such as "Message to search-team".
        const canSaySearch = !isMultiline && ![element.getAttribute("placeholder"), labelOf(element)].some(each => kMessage.test(plain(each)));
        const isSearch = each => role === "searchbox" || each?.getAttribute("role") === "search" || !!each?.closest?.("[role=search], search") || (canSaySearch && /(?<!re)search|busca|pesquis|filt(er|r)/.test(plain(`${element.name ?? ""} ${element.id} ${element.getAttribute("placeholder") ?? ""} ${element.getAttribute("aria-label") ?? ""} ${element.getAttribute("enterkeyhint") ?? ""}`))) || element.name === "q";
        return {
            role: role || element.tagName.toLowerCase(), name: ownName(element), isSecret: isSecret(element), isField: isField(element), isCheck: /^(checkbox|radio)$/.test(kind) || role === "checkbox" || role === "switch",
            isButton: kButtons.has(role), isLink: role === "link" && !!element.href && !/^(javascript:|#)/.test(element.getAttribute("href") ?? ""), isControl: kControls.has(role),
            isSubmit: !!form && (kind === "submit" || kind === "image"), isMultiline, isSearch: isField(element) && isSearch(form),
            isWeb: /^https?:$/.test(element.protocol), look: /\p{L}{2}|\d/u.test(nameOf(element)) ? "" : lookOf(element), about: aboutOf(element), isOfField: isOfField(element),
            isClickable: hasHand(element) || element.hasAttribute("onclick"), isFile: kind === "file", isSelect: element.tagName === "SELECT", isDisabled: element.matches(":disabled") || element.getAttribute("aria-disabled") === "true",
            form: form && {isPost: form.method === "post", isSearch: isSearch(form) || form.getAttribute("role") === "search"},
            ...(isField(element) ? pressedFrom(element) : {}),
        };
    }

    /// What a click on this element uses. When only its onclick says so, or nothing, the words that were hit can hear the click too, and so
    /// can the things around it on which the mouse is a hand, and the control around it: they are its `others`.
    function met(element) {
        const own = targetOf(element), others = [];
        if (!kControls.has(roleOf(own))) {
            if (element !== own) others.push(element);
            for (let outer = parentOf(own), isHand = true; outer; outer = parentOf(outer)) {
                const isControl = kControls.has(roleOf(outer));
                isHand &&= hasHand(outer);
                if (isHand || isControl) others.push(outer);
                if (isControl) break;
            }
        }
        return {...describe(own), others: others.map(describe)};
    }

    /// What the page says around a frame that is in it.
    function around({number}) {
        const element = [...everyElement()].find(each => isFrame(each) && frameNumber(each) === number);
        return element ? aboutOf(element) : null;
    }

    const byRef = ref => {
        const element = refs.get(ref)?.deref();
        return element?.isConnected ? element : null;
    };

    /// The top element at a point of this frame, through open and closed shadows. Not our own border: the mouse of the agent goes through it.
    function hit(x, y) {
        let element = null;
        for (let root = document; root;) {
            const inside = root.elementsFromPoint(x, y).find(each => each !== border && each.getRootNode() === root);
            if (!inside) break;
            element = inside;
            root = shadowOf(element);
        }
        return element;
    }

    /// What is at a point of this frame. A frame inside of it is given by its place in the list of the page.
    function at({x, y}) {
        const element = hit(x, y);
        if (!element) return null;
        if (isFrame(element)) return {frame: frameNumber(element)};
        return met(element);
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

    function focusedElement() {
        let element = document.activeElement;
        while (element && shadowOf(element)?.activeElement) element = shadowOf(element).activeElement;
        return element;
    }

    /// The field that had the focus when it was last asked for: letters go on into it without judging it anew.
    let typedIn = null;
    const isTyping = () => !!typedIn && document.hasFocus() && focusedElement() === typedIn;

    function focused() {
        const element = typedIn = focusedElement();
        if (!document.hasFocus() || (element && isFrame(element))) return null;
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

    // ─── Files ───────────────────────────────────────────────────────────────

    /// The field that wanted files at the last click, which can be in no document, and the parts of the files on their way to a field.
    let chosen = null, pieces = [];
    const choose = element => void (chosen = element);

    /// The field for files that a ref means: itself, that of its label, or the only one inside of it.
    function fileFieldOf({ref, isChosen}) {
        if (isChosen) return chosen;
        const own = targetOf(byRef(ref));
        if (isFileField(own)) return own;
        const inside = allIn(own).filter(isFileField);
        return inside.length > 1 ? inside : inside[0];
    }

    function fileField({ref, isChosen, prefix = ""}) {
        if (isChosen ? !chosen : !byRef(ref)) return null;
        const field = fileFieldOf({ref, isChosen});
        if (Array.isArray(field)) return {several: field.map(each => lineOf(each, prefix))};
        return field ? {isField: true, isMultiple: field.multiple, isDisabled: field.matches(":disabled")} : {isField: false};
    }

    /// Keeps a part of a file. Gives how many there are, so that a page that came anew meanwhile is noticed.
    function takePiece({index, data}) {
        if (!index) pieces = [];
        return pieces.push(Uint8Array.from(atob(data), letter => letter.charCodeAt(0)));
    }

    /// The files of all parts, as a list that a field or a drop can have. Nothing when a part is missing.
    function listOf(files) {
        const list = new DataTransfer(), all = pieces;
        pieces = [];
        for (const {name, type, size, pieces: count} of files) {
            const file = new File(all.splice(0, count), name, {type});
            if (file.size !== size) return null;
            list.items.add(file);
        }
        return list;
    }
    const kNotWhole = "The files did not arrive as a whole. Try again";

    function upload({ref, isChosen, files}) {
        const element = fileField({ref, isChosen})?.isField && fileFieldOf({ref, isChosen}), list = listOf(files);
        chosen = null;
        if (!element) return {problem: "The field for files is gone. Read the page again"};
        if (!list) return {problem: kNotWhole};
        element.files = list.files;
        ["input", "change"].forEach(name => element.dispatchEvent(new Event(name, {bubbles: true, composed: true})));
        return {isDone: true};
    }

    /// Tells the thing at the middle of a ref what is held over it. Gives if the page answered, as one does that takes a drop.
    function tellDrag(ref, name, dataTransfer) {
        const element = byRef(ref);
        if (!element) return false;
        const box = element.getBoundingClientRect(), clientX = box.x + box.width / 2, clientY = box.y + box.height / 2;
        return !(hit(clientX, clientY) ?? element).dispatchEvent(new DragEvent(name, {bubbles: true, cancelable: true, composed: true, clientX, clientY, dataTransfer}));
    }

    /// If the page takes files there. It gets to know only that some are held over it.
    async function takesDrop({ref}) {
        byRef(ref)?.scrollIntoView({block: "center", inline: "center", behavior: "instant"});
        const held = new DataTransfer();
        held.items.add(new File([], "file"));
        const isEntered = tellDrag(ref, "dragenter", held);
        await new Promise(done => setTimeout(done, 100)); // some show the place for the drop only now
        const isTaken = tellDrag(ref, "dragover", held) || isEntered;
        tellDrag(ref, "dragleave", held);
        return isTaken;
    }

    async function dropFiles({ref, files}) {
        const list = listOf(files);
        if (!list) return {problem: kNotWhole};
        tellDrag(ref, "dragenter", list);
        await new Promise(done => setTimeout(done, 100));
        tellDrag(ref, "dragover", list);
        return tellDrag(ref, "drop", list) ? {isDone: true} : {problem: "The files were dropped there, and the page did not say that it took them. Look at the page before you try again"};
    }

    // ─── Frames, pictures and the border ─────────────────────────────────────

    /// The place of a frame in the list of its page is known on both sides of it, also between two sites.
    const placeIn = (list, wanted) => {
        for (let i = 0; i < list.length; ++i) if (list[i] === wanted) return i;
        return -1;
    };
    /// What has another page inside of it. One without a window for us, such as an embed, has no number either, and nobody clicks there.
    const isFrame = element => /^(I?FRAME|FENCEDFRAME|EMBED)$/.test(element.tagName) || (element.tagName === "OBJECT" && !!element.contentWindow);
    const frameNumber = element => placeIn(window.frames, element.contentWindow);

    /// If a frame is drawn in another size, turned or mirrored. A point of the page is then not where it seems to be in the frame.
    function isBent(element) {
        const box = element.getBoundingClientRect();
        if (Math.abs(box.width - element.offsetWidth) > 1 || Math.abs(box.height - element.offsetHeight) > 1) return true;
        for (let each = element; each; each = parentOf(each)) {
            const {transform, rotate, scale, offsetPath} = getComputedStyle(each);
            if (rotate !== "none" || !/^(none|1)$/.test(scale) || offsetPath !== "none") return true;
            if (transform !== "none" && !/^matrix\(1, 0, 0, 1, /.test(transform)) return true;
        }
        return false;
    }

    function place() {
        lookForSecrets(); // each tool asks for the places first, so a field is known before a button of the page makes text of it
        const boxes = {};
        for (const element of everyElement()) {
            if (!isFrame(element)) continue;
            const box = element.getBoundingClientRect(), style = getComputedStyle(element);
            boxes[frameNumber(element)] = {x: box.x + parseFloat(style.borderLeftWidth) + parseFloat(style.paddingLeft), y: box.y + parseFloat(style.borderTopWidth) + parseFloat(style.paddingTop), isBent: isBent(element)};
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

    return {tree, find, text, at, around, locate, focused, isTyping, fill, choose, fileField, takePiece, upload, takesDrop, dropFiles, place, cover, showBorder, hasSecret, has: ({text: wanted}) => plain(clean(document.body?.innerText ?? "")).includes(plain(wanted)), hasRef: ({ref}) => !!byRef(ref)};
})();
