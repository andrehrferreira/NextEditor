const at = id => document.getElementById(id);
const ask = (ask, more = {}) => chrome.runtime.sendMessage({ask, ...more});
const made = (name, text, ...inside) => {
    const element = document.createElement(name);
    element.textContent = text;
    element.append(...inside);
    return element;
};

async function show() {
    const {rules, always} = await ask("state");
    for (const list of ["closed", "local", "scripts"]) at(list).replaceChildren(...rules[list].map(host => {
        const out = made("button", "Take out");
        out.onclick = async () => (await ask("change", {list, host, isIn: false}), show());
        return made("li", host, out);
    }));
    at("files").checked = rules.files;
    at("always").replaceChildren(...Object.entries(always).map(([name, hosts]) => {
        const part = made("details", "", made("summary", `${name} (${hosts.length})`), made("p", hosts.join(", ")));
        part.lastChild.className = "dim";
        return part;
    }));
    at("log").replaceChildren(...(await ask("log")).slice(0, 300).map(([when, ...rest]) => made("tr", "", ...[new Date(when).toLocaleString(), ...rest].map(each => made("td", each)))));
}
for (const form of document.querySelectorAll("form")) form.addEventListener("submit", async event => {
    event.preventDefault();
    const field = form.querySelector("input"), {problem} = await ask("change", {list: form.dataset.list, host: field.value, isIn: true});
    field.value = problem ? field.value : "";
    field.setCustomValidity(problem ?? "");
    field.reportValidity();
    show();
});
at("files").onchange = () => ask("files", {isOn: at("files").checked});
at("clear").onclick = async () => (await ask("clearLog"), show());
show();
