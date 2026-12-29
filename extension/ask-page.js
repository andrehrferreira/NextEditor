const NOT_YET = 700; // milliseconds in which a click was meant for another window
const at = id => document.getElementById(id);
const question = await chrome.runtime.sendMessage({ask: "question"});
if (!question) window.close();
at("title").textContent = question.title;
at("site").textContent = question.site;
at("detail").textContent = question.detail;
at("who").textContent = `Conversation: ${question.who}. The text above can come from the page.`;
at("lasting").hidden = !question.isLasting;
for (const [id, isYes] of [["yes", true], ["no", false]]) at(id).addEventListener("click", event => event.isTrusted && chrome.runtime.sendMessage({ask: "answer", isYes}));
setTimeout(() => at("yes").disabled = false, NOT_YET);
