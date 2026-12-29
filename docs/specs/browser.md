# The browser of the person

An agent in the editor, of any account and any AI, works in the Chrome of the person: it opens pages, reads, clicks, types and takes pictures. The limits are in the extension, never in the model.

It cannot be installed yet: `kIsReady` in `src/browser/browser.h` and `IS_READY` in `python/nextbrowser.py` hold it back until each fault of its safety review is corrected with a test. Then both go, with this line.

## Parts

```
agent ── MCP ── python/nexteditor_mcp.py ── pipe NextBrowser-<process> ── nextbrowser.exe ── native messaging ── extension/ ── tabs
```

- `extension/`: Manifest V3, plain JavaScript, nothing to build. A fixed `key` gives it always the same id. It decides what is allowed.
- `nextbrowser.exe` (`src/browser/`): the bridge. Chrome starts it and ends it. One serves every window and conversation. It opens a named pipe only for this user of Windows, and no port of the network. It carries lines and decides nothing.
- `python/nextbrowser.py`: the tools, their descriptions and the pipe. It speaks only with a `nextbrowser.exe` that runs from the folder of the installation and whose process is the one in the name of the pipe. The host (nexthost.exe) is not needed.

`nextbrowser.exe` started by hand, or by the command "Browser: Connect Chrome", asks in a box of Windows and then copies itself and the extension to `%APPDATA%/NextEditor/browser`, writes the file for Chrome there, and its path in `HKCU\Software\Google\Chrome\NativeMessagingHosts\com.nexteditor.browser`. `--remove` takes that out. The person loads the folder once in `chrome://extensions`. An agent can open the box, but no tool of the editor can press its button.

## Messages

- Pipe: one line `{"method", "who", "parameters"}`, and one line `{"result"}` or `{"error"}`. The bridge adds the process that asks, as Windows says it.
- Chrome: `{"id", "process", "request"}` to the extension, `{"id", "result" | "error"}` back. `{"cancel": id}` when the program that asked has ended, and `{"files": mark}` at the start and when the files of the extension changed.
- Chrome closes, or the extension is off: the bridge ends, and the call that waits fails with the reason.

## Tools

| Tool | What it does |
|---|---|
| `browser_tabs` | lists, opens and closes the tabs of the group |
| `browser_do` | steps in one call: go, back, forward, reload, click, double, right, hover, drag, type, key, scroll, fill, wait, upload, resize |
| `browser_read` | tree with refs, controls only, text, find, console, network |
| `browser_picture` | the page, or a part of it |
| `browser_script` | JavaScript, where the person turned it on |
| `browser_record` | the steps as a GIF |

They are in the list once Chrome was connected on this computer. A step answers with a word, a page with at most 8,000 letters, and `from` gives the next part. A picture is at most 1,280 wide. `x` and `y` are points of the last picture of that tab.

## What is allowed

| | |
|---|---|
| Tabs | only those in the group "NextEditor", and one that the person hands over with a click on the extension |
| Sites | all, without a question, but the closed ones |
| Closed for good | pages of the browser, the stores of extensions, banks, payments and password managers: the list in `extension/guard.js`, and names that say it (below). The person can add sites, and nobody can take these away in the settings |
| Closed until the person allows it | addresses of this computer and of the local network (the extension asks once for each), and `file://` (a switch) |
| Fields for passwords, cards and one-time codes | never read, filled or typed in, and covered in pictures. So is a key that the page shows as text (below) |
| Buying, sending, publishing, deleting, giving access, accepting terms, saving, creating, uploading, downloading | the extension asks each time, with what will happen and the site of the frame where it happens. No answer in 110 seconds is a no |
| Keys | Enter in a field asks, but in a search. Space on a box asks as a click does. A letter outside of a field, and alt or ctrl with a letter, can be a shortcut of the page: it asks. The clipboard has no key |
| Uploads | the question shows the whole path of each file, behind links too. Files with keys and passwords (`.env`, `id_rsa`, `*.pem`, `.ssh/`, a private key in any file, and the like) are refused |
| Downloads | while an agent works in any tab, each download asks, because Chrome does not say which tab began it. So one of the person can be asked about too. After that, those of the sites that the tabs of the group have |
| Questions of the page (`confirm`, `prompt`) and permissions of Chrome | the person answers |
| JavaScript | off, until the person turns it on for a site. It does not run while a secret field of the page has something in it |
| Cookies, storage, headers and bodies of requests | no tool gives them |

- While it works the page has a border and a Stop button. Stop, there or on the extension, ends every call at once, and nothing works again until the person says so on the extension, also after Chrome or the extension started again. "Cancel" in the bar of Chrome is the same.
- The questions are pages of the extension in a window of their own. It takes an answer only from there, and the tools reach only tabs of the group.
- What comes from a page is in a frame that names it as data, each line with `> ` in front and the tags of the editor made harmless.
- A page cannot speak with the extension or the bridge: nothing is connectable or accessible from outside.
- The log is in the extension: time, conversation, step and address without its query. Never what was typed.

## Names that say bank

A list never has every bank, and a word such as "bank" or "pay" is also in the names of ordinary sites. What is closed for good cannot be opened by the person, so a wrong guess costs more here than a question. The rules, in `saysMoney` of `guard.js`:

- Each part of the host between two dots is looked at without its hyphens, but the last one.
- The whole part is such a word: `bank`, `netbanking`, `pay`, `payments`, `pagamentos`, `wallet`, `vaultwarden`. So `bank.example.com` is closed, and `payroll` and `repay` are not.
- Or it begins or ends as names of banks do: `bankof…`, `…bank`, `banco…`, `…banco`, `banque…`, `sparkasse`, `raiffeisen`, `…creditunion`, `…fcu`. A word in the middle says nothing: `riverbankcomputing`, `burbankca` and `bankrate` are open.
- Not when it is an ordinary word with that end or beginning: food, blood, data, image, question, power, river, world bank, `bancodeimagens`, `bancosdejardim` and the others of `NO_BANK`.
- Names of payment companies follow no rule (`…pay` is also in `repay`), so those are only in the list. The page `checkout.` of a shop is open: buying asks there, and card fields stay shut.
- Not for an address of this computer, such as `bank.localhost`: that is what the person builds.

A bank whose name says nothing and that is not in the list is open. The person can close it. An ordinary site that is closed by its name is a fault of `NO_BANK`: add the word and a line to the test.

## Names that lead home

A name such as `127.0.0.1.nip.io` leads to this computer. One with such an address in it asks before it is opened. For the others Chrome says only with the answer where it came from: then the page is shut until the person says yes, but the one request for it was made. Behind a proxy the address is the one of the proxy, known by its port, and nothing is asked.

## Secrets as text

A page can show a password with an eye, or a key once after it made it. These are taken out of all text and covered in pictures: what a secret field of that page had in it, keys with a known beginning (`sk_live_`, `ghp_`, `AKIA`, a private key…), and a row of 16 letters and digits or more beside words such as "API key", "token" or "password". A field named only "code" is secret, but not one for a postal, promotion, product or such a code.

What stays open: a password or short code that the page writes as text and that was never in a field, a secret in an image or a canvas, and a field whose names say nothing.

## What the files of the extension protect, and what not

The extension is loaded unpacked, from a folder of the person. The bridge tells the extension a mark of the texts of its files. When it is another one than the person agreed to, nothing works until they press "Load the new files" on the extension, which says that the files changed. This is so after an update of the editor that changed them, and also when Chrome started again and loaded them by itself. Before, a change of a file was loaded by itself.

- It protects against what happens by accident or in passing: a build, a tool that writes in the folder, a page that talks a model into a small change of `guard.js`. It is seen, and the person decides.
- It does **not** protect against a program that wants to get around it. An agent with a shell can write all that the person can: the files together with this check, the bridge, the mark that Chrome keeps, or start a Chrome of its own with the profile. After the next start of Chrome such files run, and nothing here can prove that they are the right ones. The limits hold for the tools of the browser, not for a shell.
- What would hold more: an extension that is packed and signed by the store, whose files Chrome checks itself. A shell still stays outside of it.

An agent does not write in that folder. It is a rule in the words of the tools, and no wall.

## One site that takes the model to another

A page can tell the model to carry what it read elsewhere in an address. Done against it:

- Every page is framed as data.
- `go` to another site asks the person, with the whole address, when it can carry data: more than 150 letters after the host, an e-mail address, 8 digits or more in a row, or a very long name of host.
- Closed sites stay closed however they are reached, also after a redirect and inside of a frame of an allowed page.
- The log shows each site.

What stays open: a few words in a short address, words typed in a field of a page that sends by itself, and a button with a harmless name that does something else. The names of buttons are known in English, Portuguese and Spanish; a button without a name is asked about. Links that say "add" or "create" only open a page and do not ask. Programs outside of these tools, such as a shell of the agent, are not held by the extension. JavaScript that the person turned on runs in the page and can do what the page can: cookies and storage are hidden from it and their values are taken out of the answer, which stops an accident and not an attack. The page says so where it is turned on.

## Checks

`tests/test_browser.py` starts the installed Chrome without a window, with a profile in `zig-out/tests`, loads the extension through the pipe of the debugger (`Extensions.loadUnpacked`) and uses the real bridge. On Windows Chrome finds the bridge only by the registry, which a test does not change, so the test itself starts it and stands between the two. That last step is checked by hand. It watches a copy of the files, which a test changes. Every name leads to this computer there, so the tests allow their hosts first. `NEXTBROWSER_EXTENSION` names another extension, such as an older one to see a test fail.
