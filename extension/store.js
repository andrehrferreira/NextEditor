// What the extension remembers. The person changes the rules in the pages of the extension, and nothing else does.

/// Sites that the person closed, local addresses that they allowed, sites where JavaScript is on, and if files of the computer are open.
const RULES = {closed: [], local: [], scripts: [], files: false};
const LONGEST_LOG = 1000;

for (const area of [chrome.storage.local, chrome.storage.session]) area.setAccessLevel({accessLevel: "TRUSTED_CONTEXTS"});

export const rules = () => chrome.storage.local.get(RULES);

/// Adds a host to a list of the rules, or takes it out.
export async function change(list, host, isIn) {
    const now = (await rules())[list].filter(each => each !== host);
    await chrome.storage.local.set({[list]: isIn ? [...now, host].sort() : now});
}

let writing = Promise.resolve();
/// One line of the log: when, who, what and where. Never what was typed.
export function note(who, what, where) {
    writing = writing.then(async () => {
        const {log} = await chrome.storage.local.get({log: []});
        await chrome.storage.local.set({log: [...log, [Date.now(), who, what, where]].slice(-LONGEST_LOG)});
    }).catch(() => {});
}

/// The groups of the extension, until Chrome closes, and if the person stopped it, until they let it work again.
export const state = async () => ({...await chrome.storage.session.get({groups: []}), ...await chrome.storage.local.get({isStopped: false})});
export const keepGroups = groups => chrome.storage.session.set({groups});
export const keepStopped = isStopped => chrome.storage.local.set({isStopped});
