const NOT_YET = 700; // milliseconds in which a click or a key was meant for another window
const at = id => document.getElementById(id), opened = Date.now();
let lastKey = 0;
const question = await chrome.runtime.sendMessage({ask: "question"});
if (!question) window.close();
at("title").textContent = question.title;
at("site").textContent = question.site;
at("detail").textContent = question.detail;
at("who").textContent = `Conversation: ${question.who}. The text above can come from the page.`;
at("lasting").hidden = !question.isLasting;
at("hour").hidden = !question.canLast;
for (const [id, answer] of [["yes", {isYes: true}], ["hour", {isYes: true, isHour: true}], ["no", {isYes: false}]]) at(id).addEventListener("click", event => event.isTrusted && chrome.runtime.sendMessage({ask: "answer", ...answer}));

/// Y and N answer. Who was writing in another window when this one came answers nothing, also not with Enter: a key counts after a short rest.
addEventListener("keydown", event => {
    const now = Date.now(), isEarly = now - Math.max(lastKey, opened) < NOT_YET;
    if (event.key !== "Tab") lastKey = now;
    if (!/^([yn ]|Enter)$/i.test(event.key) || event.ctrlKey || event.altKey || event.metaKey) return;
    if (isEarly || event.repeat || !event.isTrusted) return event.preventDefault();
    if (/^[yn]$/i.test(event.key)) chrome.runtime.sendMessage({ask: "answer", isYes: /y/i.test(event.key)});
}, true);
setTimeout(() => at("yes").disabled = at("hour").disabled = false, NOT_YET);
