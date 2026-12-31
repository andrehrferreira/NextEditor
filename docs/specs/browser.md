# The browser of the person

An agent in the editor, of any account and any AI, works in the Chrome of the person: it opens pages, reads, clicks, types and takes pictures. The limits are in the extension, never in the model.

## Parts

```
agent ── MCP ── python/nexteditor_mcp.py ── pipe NextBrowser-<process> ── nextbrowser.exe ── native messaging ── extension/ ── tabs
```

- `extension/`: Manifest V3, plain JavaScript, nothing to build. A fixed `key` gives it always the same id. It decides what is allowed.
- `nextbrowser.exe` (`src/browser/`): the bridge. Chrome starts it and ends it. One serves every window and conversation. It opens a named pipe only for this user of Windows, and no port of the network. It carries lines and decides nothing.
- `python/nextbrowser.py`: the tools, their descriptions and the pipe. It speaks only with a `nextbrowser.exe` that runs from the folder of the installation and whose process is the one in the name of the pipe. The host (nexthost.exe) is not needed.

`nextbrowser.exe` started by hand, or by the command "Browser: Connect Chrome", asks in a box of Windows and then copies itself and the extension to `%APPDATA%/NextEditor/browser`, writes the file for Chrome there, and its path in `HKCU\Software\Google\Chrome\NativeMessagingHosts\com.nexteditor.browser`. `--remove` takes that out. The person loads the folder once in `chrome://extensions`. An agent can open the box, but no tool of the editor can press its button.

Chrome gives the extension a port also when no bridge is behind it. So the extension says "Connected" only when the bridge spoke, which is the first that it does. Until then its icon has a "!", and its window says "Not connected to the editor.", why, and what to run.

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

- **Points after a picture of a region.** Each picture has a number. After one of a region, a step with `x` and `y`, and a next `region`, has to say `picture`: the number of that part, or that of the whole page. Without it nothing is clicked, and the answer says both numbers. A new picture of the whole page ends all before it, and then no number is needed. Refs need none. It costs about 60 tokens in the list of tools and 40 with a picture of a region, which is less than one click beside.
- **`type`, and `fill` of a field of text, are keys**, so a field that searches when a key goes up finds something. Over 200 letters only the last 20 are keys, and the rest is written at once. So is all up to the last new line: Enter and Tab are never keys of a text. When the page moves the focus, the next letter is judged anew: it stops before a secret field, a button or the page, and says after how many letters. An accent that stands alone and a small picture are written without a key.

## What is allowed

| | |
|---|---|
| Tabs | only those in the group "NextEditor", and one that the person hands over with a click on the extension |
| Sites | all, without a question, but the closed ones |
| Closed for good | pages of the browser, the stores of extensions, banks, payments and password managers: the list in `extension/guard.js`, and names that say it (below). The person can add sites, and nobody can take these away in the settings |
| Closed until the person allows it | addresses of this computer and of the local network (the extension asks once for each), and `file://` (a switch) |
| Fields for passwords, cards and one-time codes | never read, filled or typed in, and covered in pictures. So is a key that the page shows as text (below) |
| Buying and deleting | the extension asks each time, with what will happen and the site of the frame where it happens. No answer in 110 seconds is a no. Nothing else asks (the owner chose so on 28 December 2026): sending, publishing, saving, giving access, accepting terms, uploads and downloads are done and written in the log of the extension, with their kind |
| What counts as buying or deleting | the name of the thing, in English, Portuguese and Spanish, with a few words of French, German, Italian and Dutch (`kinds.js`). A name that only agrees, such as "OK", "Confirm" or "Continue", and a button without a name count by the words around them: the box over the page, the form, the text beside it, the title of the page, and what is chosen in the form. In a frame the words around the frame count too. `tests/names_that_ask.js` has the names of every day |
| The question | the keyboard is on No. Y and N answer, but no key counts in the first 0.7 seconds, nor less than 0.7 seconds after another one, so that who writes in another window answers nothing. For a deletion there is also a yes for all deletions on this site for 1 hour: Stop and a new start of the extension end it. There is none for buying |
| Clicks | what is at the point counts as much as the ref: a part of the page with a button in its middle asks as the button does. So does the picture or the price in a button that a page made of plain parts, on which the mouse is a hand. It is judged with the mouse on it for 150 milliseconds, because some buttons show only then, and once more right before the button of the mouse goes down, and before a drag lets go: when something that buys or deletes came there meanwhile, nothing is pressed and the answer says so. What is left are the few milliseconds between that look and the press. Never judged is the Stop button of the extension, which the click goes through. The question names the control that is pressed, and of plain parts the gravest one; a button without a name is shown by its title or class |
| Deletions that do not ask | what only changes what is seen, or can be put back at once: "Clear filters", "Remove filter", "Reset zoom", a tag taken out of its field, something out of a cart, a list or the favorites |
| Frames that are bent | no click in a frame that its page shows in another size, turned or mirrored: the point that is judged would be another one than the point that is met. An `object` with a page in it counts as a frame, and nobody clicks in an `embed` |
| Keys | Enter in a field counts as the button that it presses: the option that the list of the field has marked, or else the first button of its form. The question names it. Space on a button counts as a click. Delete and # on the page, outside of a field, delete. Other shortcuts are only written in the log. The clipboard has no key |
| Uploads | no question. Files with keys and passwords (`.env`, `id_rsa`, `*.pem`, `.ssh/`, a private key in any file, and the like) are refused, in python/nextbrowser.py before anything goes to Chrome, and again in the extension |
| Where the files go | the ref is a field for files, its label, or a thing with one such field in it: it gets them, hidden or not. Of anything else the extension holds back the window of Windows for files, clicks, and gives them to the field that asked, also one that is in no document. When none asked in 3 seconds, the files are dropped there, if the page takes a drop. In a frame of another site nothing is clicked, because the window cannot be held back there |
| The window of Windows for files | held back from the first step that presses something (click, double, drag, key, fill, upload) until 5.5 seconds after the call, also from a click of the person in that tab. A step that would open it says to use `upload` |
| Large files | up to 690 KB in the call itself. Larger ones go first in parts of that size (`browser_part`, which is in no list of tools), at most 100 MB in one call. The extension forgets them after the call, or after 10 minutes |
| Downloads | no question. One that begins while a call of an agent works, or up to 5 seconds after it, is written in the log. Chrome does not say which tab began it, so one of the person can be there too. Later only one that the debugger saw a tab of the group begin |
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

A name such as `127.0.0.1.nip.io` leads to this computer. One with such an address in it asks before it is opened. For the others Chrome says only with the answer where it came from: then the page is shut until the person says yes, but the one request for it was made. `webRequest` says it also for a tab that a page opened, which loads before the debugger is there. Behind a proxy the address is the one of the proxy, which the debugger knows by its port, and nothing is asked. `webRequest` has no port: it leaves out an address that was seen as a proxy, so a name that leads to the same address as a proxy of this computer is not found in such a tab.

## Secrets as text

A page can show a password with an eye, or a key once after it made it. These are taken out of all text and covered in pictures: what a secret field of that page had in it, keys with a known beginning (`sk_live_`, `ghp_`, `AKIA`, a private key…), and a row of 16 letters and digits or more beside words such as "API key", "token" or "password". A field named only "code" is secret, but not one for a postal, promotion, product or such a code. The same for "card", "credit card" and the like, and for a field with a number of 13 to 19 digits in it, but not in a search or when its name says phone, tax number, barcode or tracking.

What stays open: a password or short code that the page writes as text and that was never in a field, a secret in an image or a canvas, and a field whose names say nothing.

## What the files of the extension protect, and what not

The extension is loaded unpacked, from a folder of the person. The bridge tells the extension a mark of the texts of its files. When it is another one than the person agreed to, nothing works until they press "Load the new files" on the extension, which says that the files changed. This is so after an update of the editor that changed them, and also when Chrome started again and loaded them by itself, or the person did it in `chrome://extensions`.

The page with that button (`popup.html` as a tab) opens by itself in front, once for each change of the files. It does not open while the person has stopped the extension, but when they let it work again. If they close it, it stays closed, also after a new start of Chrome. A reload in `chrome://extensions` closes it, so it opens once more after that. The error that the agent gets says where the button is: that page, the icon in the bar of Chrome, or the address of the page.

The editor brings its own files there at its start, when the bridge or any file of the extension beside it is newer than the copy (`nextbrowser --refresh`). An older editor does not write over the files of a newer one. The person has nothing to do in chrome://extensions: "Load the new files" on the page that opens, or after a click on the icon, which says "new".

- It protects against what happens by accident or in passing: a build, a tool that writes in the folder, a page that talks a model into a small change of `guard.js`. It is seen, and the person decides.
- It does **not** protect against a program that wants to get around it. An agent with a shell can write all that the person can: the files together with this check, the bridge, the mark that Chrome keeps, or start a Chrome of its own with the profile. After the next start of Chrome such files run, and nothing here can prove that they are the right ones. The limits hold for the tools of the browser, not for a shell.
- What would hold more: an extension that is packed and signed by the store, whose files Chrome checks itself. A shell still stays outside of it.

An agent does not write in that folder. It is a rule in the words of the tools, and no wall.

## One site that takes the model to another

A page can tell the model to carry what it read elsewhere in an address. Done against it:

- Every page is framed as data.
- `go` to another site does not ask. In the log it is "address with data" when it can carry data: more than 150 letters after the host, an e-mail address, 8 digits or more in a row, or a very long name of host.
- Closed sites stay closed however they are reached, also after a redirect and inside of a frame of an allowed page.
- The log shows each site.

What stays open: what a page shows only more than 150 ms after the mouse came (`HOVER` in `extension/tools.js`), a few words in a short address, words typed in a field of a page that sends by itself, and a button with a harmless name that does something else. The names of buttons are known in English, Portuguese and Spanish; a button without a name is asked about. Links that say "add" or "create" only open a page and do not ask. Programs outside of these tools, such as a shell of the agent, are not held by the extension. JavaScript that the person turned on runs in the page and can do what the page can: cookies and storage are hidden from it and their values are taken out of the answer, which stops an accident and not an attack. A script can also wait in the page for a password that is typed later, and nothing here corrects that. The notice says so where it is turned on.

## Checks

`tests/test_browser.py` starts the installed Chrome without a window, with a profile in `zig-out/tests`, loads the extension through the pipe of the debugger (`Extensions.loadUnpacked`) and uses the real bridge. On Windows Chrome finds the bridge only by the registry, which a test does not change, so the test itself starts it and stands between the two. That last step is checked by hand. It watches a copy of the files, which a test changes. Every name leads to this computer there, so the tests allow their hosts first. `NEXTBROWSER_EXTENSION` names another extension, such as an older one to see a test fail.
