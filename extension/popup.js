const at = id => document.getElementById(id);
const ask = (ask, more = {}) => chrome.runtime.sendMessage({ask, ...more});
let now;

async function show() {
    now = await ask("state");
    const {tab, isConnected, isStopped, isWorking, isChanged} = now, isOn = tab && now.rules.scripts.includes(tab.host);
    at("state").textContent = isStopped ? "Stopped. No agent can use the browser." : !isConnected ? "Not connected to the editor." : isChanged ? "Waiting for you." : isWorking ? "An agent is working." : "Connected. Agents can work in the tabs of the group NextEditor.";
    at("problem").textContent = isConnected || isStopped ? "" : `${now.problem} Run “Browser: Connect Chrome” in the editor, or nextbrowser.exe.`;
    at("stop").hidden = isStopped;
    at("goOn").hidden = !isStopped;
    at("changed").hidden = isStopped || !isChanged;
    at("give").hidden = !tab || tab.isOurs;
    at("takeBack").hidden = !tab?.isOurs;
    at("site").textContent = tab?.host ?? "";
    at("scripts").hidden = !tab?.host;
    at("scripts").textContent = isOn ? "Turn JavaScript of agents off here" : "Let agents run JavaScript here";
    at("scripts").title = "A script can do what the page can: also use what you are signed in to, buy or send without a question";
    at("scripts").onclick = () => change("change", {list: "scripts", host: tab.host, isIn: !isOn});
}
const change = async (name, more) => (await ask(name, more), show());
at("stop").onclick = () => change("stop");
at("goOn").onclick = () => change("goOn");
at("give").onclick = () => change("give", {tab: now.tab.id});
at("takeBack").onclick = () => change("takeBack", {tab: now.tab.id});
at("useFiles").onclick = () => change("useFiles");
at("settings").onclick = () => chrome.runtime.openOptionsPage();
await ask("connect");
show();
