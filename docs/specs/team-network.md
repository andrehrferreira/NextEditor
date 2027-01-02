# The network of a team

Built: step 1, the list of members and `nextlink` ([link/](../../link/README.md)), and of step 2 the door `nextdoor`, the words it speaks (`door-talk`) and the [guide of the server](../team-server.md); [Steps](#steps) says what is missing. Nothing of it is in the editor yet. It is a part of the [host](nexthost.md) and uses the [AI services](ai-services.md). What is marked with (?) was not tried or confirmed.

## Goal

A team that makes games shares large files, projects, AI services and graphics cards between its computers. One person makes the network and gives a code to the others, and approves each one. Only who was approved reaches anything, and one press takes somebody out.

- **Not a VPN of Windows.** No driver, no administrator, no network card that other programs see. The network belongs to NextEditor, so a member reaches what the editor offers and nothing else of the computer.
- **git stays for the project, and the assets are not in it.** `.gitignore` names them. Only the current version of each one exists, on the computers of the team.
- **It costs no tokens.** Nothing here writes to a conversation, wakes one or adds a tool. Only a request to an AI service costs, and what it costs is the request itself.

## Decided

| What | Why |
|------|-----|
| No history of assets | Order of the owner: the history of binaries is what makes git heavy |
| The server passes on connections and holds no asset | Order of the owner |
| Connections by [iroh](https://docs.rs/iroh/latest/iroh/) 1.x: a PC is called by its key, direct when the modems allow it, else through a relay of our own | It has the way through the modems, encryption and identity in one. Its servers are not used: the endpoint starts from `Builder::empty()`, with only our relay |
| iroh runs in a process of its own, `nextlink.exe`, in Rust | It has no binding for C++. When it falls, the host starts it again |
| The pieces of files are our own protocol | iroh-blobs is not ready for production |
| Nobody sends. Who needs an asset or a folder presses **Download**; a newer one elsewhere is only told and marked | Order of the owner. A bad save then replaces nothing on the other PCs until somebody asks for it |
| One network for each PC in the first version | Files are in a folder with the name of the network, so more can come |

## Programs

| Program | Has | Does not have |
|---------|-----|---------------|
| `nexthost.exe`, part `team` | The rules: who may, which version is current, what is missing, what the page shows | Bytes of assets |
| `nextlink.exe`, started by the host | The connections, the key of this PC, the check of signatures, the cutting and the pieces | Names of projects, limits, keys of services. It opens only files that the host named |
| `nextdoor` and the program `iroh-relay`, on the server | The door (who is a member, who knocks) and the relay | Assets, requests, names of projects and files |

The host and `nextlink` speak in lines of JSON over its input and output (`PipedProgram`): `open`, `members`, `sign`, `send`, `hash`, `offer`, `withdraw`, `fetch`, `stop`, `limit`, and back `is-on`, `is-off`, `came`, `hashed`, `piece-count`, `whole`, `gone`, `gave`, `wrong-piece`, `failed`. The fields are in `link/README.md`. The bytes of a file never go through there.

**Files**, in `host/team/<network>/` of the user profile: `key.dat` (sealed by Windows), `chain.lines`, `projects.json`, `lends.json`, `uses/`, and for each project `state.lines`. `nextlink` gets the key by its input and never by a command line. The log has numbers and ids, no names of files.

**Life.** With a network on, the host stays while no window is open and starts with Windows (`team.stays`, on). Otherwise the assets of a PC would be away each time its person closes the editor. `HostPart` gets `IsNeeded()` for this, because `IsBusy()` would hold up an update of the host. An update ends `nextlink`; the downloads go on where they were.

## Who may do what

Each PC has its own key, made when it enters a network, and that key is its identity. A **person** has one or more PCs; limits and rights are of the person.

| | Owner | Second owner | Member |
|---|---|---|---|
| Approve, name the person of a PC, take a member out, make and stop a code, stop a project of somebody else | yes | yes | no |
| Name a second owner, or take that back | yes | no | no |
| Take the place of the owner | — | yes | no |
| Share a project, and say who gets it and who may change it | yes | yes | yes |
| Lend own AI services and own hardware, with limits | yes | yes | yes |
| See the use of the network (each one who lends sees who used it) | yes | yes | only their own |

A member who lends decides alone about their accounts: the owner of the network cannot turn them on.

### Entering

1. The owner opens **Team**, writes the address of the server and, the first time, its password. The editor shows a code: `relay.example.com/K7QM-4TZP-9XWD-2HNC`.
2. The other person writes their name and the code. Their screen shows **Waits for Rui** and a number of six digits.
3. The PC of the owner shows `Bia, on STUDIO-02, wants to enter. Number on her screen: 418 205`, with **Let in**, **Another PC of...** and **No**. The owner asks her for the number, which comes from her key and the code.
4. After **Let in** her PC finds itself in the list and connects. It works also when the owner answers hours later: the knock waits at the door.

- **The code opens nothing,** also when it leaks. It only lets somebody knock, 5 times an hour from one address, with a number that nobody of the team has. It is good for 7 days, 20 open knocks and until **New code**. Each removal stops it too.
- **A "yes" to a knock is only a hint.** Who waits also asks for the list, and is in when the list has them.
- **Only who made a code has its letters,** so only they open its knocks. A second owner needs the letters over the stream `team` to answer them (step 3).
- **The server cannot put itself between.** It knows only a hash of the letters. The invitation, with the key of the owner, and the knock are sealed with a key that comes from the letters.

### The list of members

A chain of small signed changes: `{"number": 12, "before": "<hash of 11>", "change": "add", "key", "person", "name", "pc", "by", "time", "sign"}`. The others are `make`, `remove`, `second`, `not-second`, `takes-over`, `rename`. `make` is the first one, and its hash is the name of the network. What is signed are the fields with their lengths and not the JSON, and a change or field that is not known refuses the list, so a new kind of change needs a new build on all PCs first. A second owner cannot add a PC to the owner or to another second owner, and `takes-over` puts out every PC of the old owner. A change counts when its signer had that right in the list just before it.

- **`nextlink` asks the door,** because it holds the key of this PC (built in `link/nextlink/src/door.rs`; proven on one PC by `link/tests/test_door_link.py` and `link/nextlink/tests/https.rs`. The host speaks it through `nextlink`: `tests/test_team_net.py`). Any member may bring a signed change to the door: its own signature says if it counts. So a door that was put back from an old backup gets what it lost.
- The whole chain is at the door and on each PC. A PC that was away asks for what comes after its last number and checks one after the other. An older chain than its own is refused, so neither the server nor a member can hide a removal from who knows it.
- **Two owners at once:** a PC writes a change only while the door answers, and the door takes only one change for each number. The second one is asked to look again. The door cannot write a change itself.
- **The door is off:** the network goes on with the list that all have. Nobody enters and nobody is taken out, and the page says so.

### Taking somebody out

The press writes the change and tells the door and all PCs that are on. Each ends its connections with that key at once, with the downloads and AI requests on them. The relay asks the door only when somebody connects, and it cannot end the connection of one key. So after a removal the door writes the file `restart-relay`, at most once in 60 s, and the server starts the relay again. Everybody on the relay is away for a moment; direct connections live on through that.

| Case | What happens |
|------|--------------|
| The member is on | Their page says that this PC was taken out of the team. **Not held:** by whom. The connections end before the change arrives, and `taken-out` of the door has no name, so the page has one only when the list came first |
| | The host deletes the key, the list and the state of this network. Their files stay, because nobody can take back a copy |
| The member is offline | Nothing is needed from their PC. All the others refuse it when it comes back, and it learns why from the door |
| Another PC was off during the removal | It asks the door for the list before it takes the first connection. When the door does not answer in 5 s it serves who it knew, and asks again every 30 s. In that time the removed PC could still get files from it, only by a direct way, because the relay is off too |
| They come back | A new code and a new key. An old key never counts again |

### When the PC of the owner dies

- **With a second owner:** they press **Take the place of the owner**. The old key is out, and all goes on.
- **Without one:** nobody can enter or be taken out, and the rest goes on. The way out is a new network with a new code. So the page asks for a second owner as soon as there are two persons, until there is one.
- **The PC was stolen and Windows is open to the thief:** whoever is first, they or the second owner, takes the other one out. A key is sealed by Windows for its user, so a locked or switched-off PC gives nothing. A second owner has to be somebody trusted as oneself, and the question says so.

### What the host does (built)

It is a part of the host, in `src/nexthost/team/`, and off until `team.enabled` is on. The operations are `team.*`: only a window asks for them, and a change needs a press of the person. Without a network no program runs, no port is open and nothing is written.

- **One program:** the host starts `nextlink.exe` from its own folder, so an update of the editor is not held up. The installer brings it ([release](release.md)). A build without it, such as `zig build` without `zig build link`, says on the page `This build has no program for the network`. After a fall it starts again after 1, 5, 15 and 60 s, and after five falls in ten minutes only by a press. It ends with the host.
- **On the disk,** in `host/team/<network>/`: the key and the letters sealed by Windows, the list, and `link.json` with the port and where each PC was. The first address of a PC is written at once, the later ones once a minute. With the door off an address is the only way to a PC, because the relay asks the door.
- **Between the PCs** the key of a line is `say`: `hello` (`build`, `number` of changes), `changes`, `code` (`letters` or null, and `time`, when it was made) and `asks-code`, which a PC says that is an owner only now.
- **The code:** every owner has the letters, because a knock cannot be read without them. A newer one takes the place of an older one, and a removal or a new owner ends it. One that another owner stopped while its maker was off ends as soon as the door is asked: `nextlink` says `failed`, `knocks`, `no-such-code`. Until the door answers, the page still shows it.
- **Leaving** is only of this PC, because nobody signs their own removal. The others see it as off until an owner takes it out, and the page says so.
- **Making that is cut off** can leave a network at the door that nobody has, one of its 20. That is accepted.
- **Starts with Windows:** the network is a reason of its own for the host to start, only with `team.stays`.
- **Who sees what:** letters only go out sealed, by `team.code` and a press. Names are only on the board of the page, and not in the log, `status`, `events`, or what an agent reads. A mod can read the board, because it is in the window; it gets no letters and changes nothing.
- **Tokens:** nothing of this writes to a conversation, wakes one or keeps one waiting.
- **Not confirmed:** if Windows asks about the firewall when `nextlink` listens outside of `127.0.0.1`. Look at it by hand on a second PC before `team.enabled` is on for anybody.

Tests: `tests/test_team.py` with a stand-in for `nextlink`, always; `tests/test_team_net.py` with the true `nextlink`, `nextdoor` and `iroh-relay`, skipped without them (`NEXTLINK`, `NEXTDOOR`, `IROH_RELAY`; `TEAM_NET=1` makes that an error).

## What the server sees

| It sees | It never sees |
|---------|---------------|
| The keys of the PCs, their internet addresses, when they are on, who talks with whom and how many bytes went through it | What goes through: the two PCs encrypt it between them |
| The names of persons and PCs, which are in the chain, and sealed invitations and knocks | Names of projects and files, prompts, answers, keys of services, the letters of a code |

It keeps the chains and the knocks, about 1 MB for a team, and no asset. When two modems let nothing direct through, the bytes of assets pass it, encrypted, and are not written down.

**On the server** (Linux, a name such as `relay.example.com`):

- `iroh-relay` as its makers publish it, with `access.http`: it asks `nextdoor` for each key that connects ([source](https://github.com/n0-computer/iroh/blob/main/iroh-relay/src/main.rs)). `client.rx` limits what one PC sends through it, 2 MB/s to begin with, so 2 GB take 17 minutes. A security fix of theirs then needs no build of ours.
- `nextdoor` beside it, from the same Rust workspace as `nextlink`, so both check the chain with the same code. Making a network needs the password of the server, made by hand with `--new-password` so that it is not in the journal. TCP 443 and UDP 7842 for the relay, TCP 8443 for the door, TCP 80 for certbot. certbot gets the certificate, and each program reads its own copy of the files (?).
- The relay asks the door by plain HTTP on `127.0.0.1`, in the product too. That port has only this question.
- Limits of the door for one address: 120 asks a minute, 10 wrong passwords an hour, 16 connections. In all: 256 connections and 20 networks.

## Messages

One protocol of iroh (ALPN), `next-team/1`, because each one more is a connection more for each two PCs. The first line of a stream says what it is for: `team`, `pieces` or `ask`. A PC of another number gets no line of ours, and the one that called shows `This PC needs a newer NextEditor`. A message is one line of JSON, at most 1 MB. What is not known in a line is ignored.

| `team`, one stream between each two PCs | Says |
|---|---|
| `hello`, `changes` | Build, last number of the chain, projects with the digest of their state, and then the changes that the other one does not have |
| `project`, `unshare` | A shared project, signed |
| `digests`, `records`, `have` | The state of the assets, see below, and which current versions are whole here |
| `editing` | `{"project", "path", "since"}`, or without `since` when it ended |
| `lends`, `uses` | What this person may use here, with what is left today and this week. The sums of a day, for the owners |

A stream `pieces` is for one file, and its first line has the `id`. The answer is `list {"count", "whole"}` and the hashes of all pieces, 32 bytes each, and when it is not whole there one bit for each piece that is. `has {"piece"}` tells each one that came there later. Then one `get {"piece"}` for each piece, answered by its number and its bytes, so that a random order and a few open pieces are possible. `gone` says that this version is not here any more, so the other one looks at the state again. `slow` says that too much is open, so it asks elsewhere and comes back.

A stream `ask` is for one request: `ask {"number", "kind", "service", "work"}`, then `waits {"place"}`, `working {"seconds"}`, and at the end `done {"cost", "files"}` with the bytes, or `no {"why", "until"}`. `ask` with a known number gives the state of that request and makes nothing twice. When the stream ends, what did not go out to the service is dropped, and what went out is finished and kept for an hour.

A PC is `off`, `calling`, `direct` or `through the server`. After a failure it is called again after 5, 15 and 60 s, then every 5 minutes, and at once when it calls itself. `nextlink` keeps the port that it chose the first time, and the last addresses are remembered, so two PCs find each other while the server is off. A PC that dies without a word is seen by iroh only after 34 s, so a small question goes every 3 s, and without an answer in 5 s the PC is `is-off`. When both call at once one of the two connections ends, and the host says `hello` after each `is-on`.

## Assets

### In the project

The project comes by git, as today (the owner, 2026-12-31). What is an asset is written once, in a part of `.gitignore` between two lines:

```
# NextEditor assets: shared by the network of the team
*.png
art/**
!art/small/
!art/small/**
# NextEditor assets end
```

- The lines are read as git reads them on Windows (`rules.cpp`, compared with `git check-ignore`). So a folder is brought back by two lines: with `!art/small/**` alone git still ignores the folder `art/small` and all in it.
- A file is an asset when these lines name it, no other line of the file does, and no later line brings it back. Without the whole part nothing is told. Only the `.gitignore` of the folder of the project is read.

- What else `.gitignore` names, such as builds and caches, is no asset and is never offered.
- The project is known by the hash of its first commit, which is the same in every clone. So git needs no file of ours, and nothing in git changes when an asset does. A clone without its history (`--depth`) asks the person which shared project it is.
- `.next-team/` has the downloads that are not whole. It is on the same disk, so that a file is put in its place by one rename, and it is kept out of git by `.git/info/exclude`.

**Take the assets out of git** on the page shows what the lines find in git today, with sizes, and after the yes writes them and calls `git rm --cached`. The person commits. On the PC of somebody who pulls that commit git deletes those files, so the host keeps them before the pull of the editor and puts them back; after a pull in a terminal they are **Not here** and one press brings them. What git has of the past stays in git too: making that smaller changes the history of everybody, and the editor does not do it.

### What is in the folder

Built (`look.cpp`, and `Meeting::TakeLook`). Each shared project with a folder here has one thread of the lowest priority. Windows tells it what changes, and it reads names, sizes and times only. nextlink hashes what has another size or time, at most 64 files at once, and sizes, times and ids are kept in `look.lines`, so the next start hashes only what is another one. It writes nothing in the folder and costs no tokens.

- A file counts when nobody changed it for 10 seconds and no program has it open for writing.
- A file that is gone is `not here`, and never told as deleted. One with the same content that is new elsewhere within 60 seconds was renamed. What was renamed while the host was off is a new file and a missing one.
- When the folder is away, or `.gitignore` has no part for assets, nothing is said, also nothing as gone.

### The state

The host has one record for each path, `{"path", "id", "size", "versions": {"3.51234": 117449613, "5.77": 33559213}, "by": "3.51234", "time", "from", "sign"}`:

- `id` is BLAKE3 of the size and of the hashes of the pieces. So the id checks the list of pieces, and the list checks each piece, before anything is in the project.
- `versions` counts for each PC how often it changed this path. One record is newer than another when it knows each count of the other. When neither does, both were made without knowing of the other: a conflict. This tells the two apart without any history.
- **The last 24 bits of a count are a mark of the content** of that change, and the count is above them: 117449613 is change 7. Who knows a higher count knows the lower ones. The same count with another mark is another change, and who knows the one does not know the other.
- A PC counts under its number in the list and a random number, the life of its state: `3.51234`. When its state is lost or broken it begins another life. Counting from 1 again would make its new changes look old, and they would be lost without a word.
- **Several versions of one path** are kept as long as none is newer than the other. Two with the same `id` are no conflict. Of one PC at most 16 are taken, so nobody can fill a path.
- `time` is only shown. It decides one thing: which of two versions comes first in the list and so keeps the plain name when a third PC gets both.
- The state is on the disk, `state.lines`, before a change is told.
- **Put back from a backup,** the state alone or the whole disk, a PC gives the same counts to other changes. The marks tell them apart, so a change made here since the backup never says plain behind: the person is asked as when both changed it. 200 thousand random runs, a quarter of them with backups, lost no change; no real disk was put back. When a count comes back that this PC does not know, it begins another life and tells its change again under it. **Not held:** what this PC made after the backup, and lost by it, is an old version for the others when it has changed the file more often since.
- A change of this PC whose record is broken on the disk says both, and is told again when the files are looked at.
- A deleted asset leaves a record without an `id`. It stays for ever, about 150 bytes, or a PC that was away for a year would bring the file back.
- A record is signed by who changed the file. A PC refuses one whose signer may not change this project, from whoever it comes. What a person with **gets** alone changes stays a difference of their copy.
- When somebody is taken out, a new PC would refuse what they signed. So the PC that took them out signs their current versions again, without changing them. A path with two versions waits until a person has chosen. **Not held:** a member who means harm can count so far for others that a path takes no more changes. Another name helps.
- What is signed has the project in it and a length before each field.

Two PCs that meet compare 256 digests, one for each group of paths. One side begins. For the groups that differ the other one answers with 6 bytes for each record (`marks`), and then only the records that one of them does not have are given and asked for (`ask`). One record of difference among 100 thousand moves 10 KB; whole groups would be 100 KB. After that each record goes to all at once, and who got a new one gives it on to those it is connected with.

**The projects of this PC (built, `projects.*`):** `projects.json` has for each shared project its name, its address in git, the rights, the folder here and the kinds that the person allowed. A project without a folder here keeps its state too. When the project moves to another folder, nothing is known of the files there and the PC begins another life: an older clone says both, and its files are not told as the newest. A list that is broken, or that another program holds, is never written over. When somebody loses the right to change a project, their current versions are signed again as when they are taken out.

**Who has what:** before a record is told, and for all that is here when the connection program starts, the host says `offer` to it. After the records each PC says with `have` which current versions are whole there, and again for each path that changes. `all` only counts between equal states; a PC with another one answers `asks-have` once, and gets each one by its mark. A PC that shares the project later than the other, or can hear the other only since the list changed, answers the same, because what was told before that is lost. A line of `team.assets` has `pcs`, how many connected PCs have its first version, and when none does `only`, the PC and since when it is off. When no PC ever said that it has it, `only` is the one that made it. It costs 12 letters for each asset at a meeting, and no tokens.

**Who may have which file:** each `offer` and each `fetch` of the host names the other PCs whose person has a right to the project (`to`), and an empty list is nobody. Without `to` every member could fetch a file whose id they know. When the rights, the list of people or the catalogue change, all files of the project are offered again with the new PCs, a part of them in each pass so that the host goes on answering, and what is on its way here is said anew too. Until a file had its turn, who had the right can still get it. The same file in two projects is for the PCs of both, also when the folder of one is in the folder of the other. What stays of a download that was stopped is for nobody.

Who may share a project and change its rights is under [projects](#projects-and-the-catalogue). **Not there yet:** the state is written whole each time, 36 MB with 100 thousand assets, so several changes have to be written together.

- A PC whose state alone was put back can make the version of another PC look old there. That PC made its version itself, so the press puts it in the Recycle Bin and nothing is lost.

### A change is told, not sent

1. A file of the rules was saved and rests for 10 s, and no program writes it any more. `nextlink` cuts it in pieces of 1 MB and hashes them, in the background.
2. The record goes out: path, id, size, who and when, a few hundred bytes. **No byte of the file moves.**
3. The other PCs mark the asset as behind. Their file stays as it is until the person there presses.

There is no fixed original: the newest version is the one that was changed last, by somebody who may change the project, and the page names them. A PC that is off tells its changes when it comes back. Until another PC has the newest version, its line says **Only on this PC**, and the notice says so again when the last window closes.

### Downloading

- **It begins with a press**, for one asset, a folder, what is marked or all. Nothing comes by itself. Before that a person needs a copy of the project, see [projects](#projects-and-the-catalogue).
- **Which PC:** for each piece the one with the shortest wait, from its measured speed and what is asked of it already. A direct PC goes before one through the server, which is only asked for what no direct one can give now. 4 open pieces for each PC, 32 together.
- **As a torrent does:** the pieces of a file come in random order, those first that the fewest others have, and a PC gives the pieces that it has while it still downloads. So two that begin at the same time get halves from each other.
- **A piece that does not come** in 3 times its usual time, at least 10 s, is asked for elsewhere too. The first one counts. When nothing is left to ask for, a piece that is still open is asked of one more PC after twice the usual time, at least 0.5 s, or a dead one holds up the end of each file.
- **A wrong piece** is thrown away, and that PC is not asked for this file any more. After 3 it is not asked for anything until the host starts again, and the page names it.
- **Half finished:** the pieces are in `.next-team/<id>.part`. After a restart they are hashed again and only the missing ones are asked for. When the asset got a new version meanwhile, the pieces that are equal are taken over and the rest is deleted.
- **Disk:** before the first piece the host looks for the size of all that is missing and 5 GB more. Without that nothing begins, and the page says how much is missing.

### Putting it in its place

After the press, and right before the rename, on the same handle, the host looks at the file that is there:

| The file in the project | What happens |
|---|---|
| Is a version that this PC got from another one | It is replaced by one rename. The old version is gone |
| Is a version that this PC made itself | It goes to the Recycle Bin, and the new one takes its place. So a state that was put back from a backup can never lose a change |
| Was changed here and there | **It is not touched** before the person chose, see below |
| Is open in a program that does not let go | It waits. `door.fbx is open in blender.exe. The new one comes when it closes` |
| Is not known to this network, such as a file from before | When it has the same hash it is taken as it is. Otherwise as changed here |

"Changed" is decided by hash. Size and time only save the work when both are the same as before.

### Two persons at the same file

- **Before:** the first change shows `Bia is working on it, since 14:05` beside the file for all, and **I work on it** says so earlier. It is a notice and not a lock, because a lock of somebody who went home stops the team.
- **Both changed it:** the line says `Changed here and by Bia`, on both PCs. **Get Bia's** puts mine in the Recycle Bin. **Get both** puts hers beside mine as `door (Bia 4f2a).fbx`. **Mine counts** makes mine the newest; hers is then behind and is not touched. **Download all** leaves these lines out and says how many.
- A third PC sees both versions with their names, and chooses which one it gets.

### Delete and rename

- **Deleted by somebody:** the line says `Bia deleted it`, and the file stays here until the person presses **Delete here too**, which puts it in the Recycle Bin. **Keep it** makes it an asset again for all.
- **Deleted by one and changed by another at once:** the change wins. **Renamed:** a deleted path and a new one with the same id within a minute. The minute is that of the PC where it was done, and the new record names the old path in `from`, so no clocks are compared. The line says from and to, and the press renames the file and downloads nothing.
- **Not there is not deleted:** a file that git or a program took away is **Not here**. Only what the person deletes for the team is told as deleted, in the view **Assets** or with **Delete** of the explorer.

### How a button is carried out

- **Where:** the host opens the shared projects when it starts, so all of this goes on without a window. `team.get` brings what is not here or behind, and `team.stop-get` stops it and also a button that waits.
- **Buttons:** `team.take`, `team.take-both` and `team.mine-counts` when both changed it, `team.delete-too` and `team.keep` when somebody deleted it, `team.rename-too` when somebody renamed it, and `team.delete`. Each sends what the line showed: the file here and the versions.
- **Only what was shown:** it is compared at the press, before each step, and last when nothing else can change the project. When it differs, nothing is done and the answer or the line of problems says `it changed meanwhile`.
- **Nothing is lost:** what a button takes away goes to the Recycle Bin, also when another PC made it, and stays at its place when the bin does not take it. Another file with the new name, or with the name beside, is never touched.
- **Who may not change the project** can only take, delete here too and rename here too.
- **A kill:** buttons are not remembered, as nobody knows after a start what the person saw. Nothing is half done then, and the same press does the rest.
- **Large and small letters:** a file whose name differs only by them is renamed. When the name of its folder does, it is refused, because the other files of the folder would be renamed too.

### "Only the current version"

| Case | What the person gets |
|------|----------------------|
| A PC was away for a month | The list of what is behind. A press gets the current version; what was between does not exist |
| Only the PC that changed it has it, and it is off | `door.fbx: only on Bia's PC, off since 18:40`, with the old file still there. A new clone has a line in the list of missing assets, and no empty file |
| Bia's disk died before anybody had it | The page offers **Take back the version of...** with who still has the one before. When nobody has one, the asset can only be made again |
| A checkout of an old commit, or another branch | The assets stay as they are now. All commits and branches have the same assets, because git does not know them |
| A published version of the game has to be built again in a year | Not possible from here. **Copy the assets of now to a folder...** makes a copy at the time of the release |

### Paths and kinds that are refused

The path of a record comes from another computer. **No PC takes the record**, and the page has a line, when the path:

- is not relative with `/`, has `..`, `:`, another letter that Windows does not allow, a control character or one that turns the direction of the text, a name of Windows such as `CON`, a short name such as `GIT~1`, which is `.git`, a point or space at the end, or is longer than 240 letters;
- is in a folder that begins with a point, or is a file of git such as `.gitignore`;
- is the name of a file for keys, such as `.env` or `id_rsa`, by the rule that the AI services have already.

These look at nothing but the path, so all PCs say the same. **The record is kept and given on, and only its file is neither offered nor fetched here**, when the path:

- is longer than 240 letters with the folder of the project;
- goes through a link or a junction: each folder is opened without following it;
- differs from another asset only by large and small letters;
- is not in the parts that the project shares, or, without parts, not named by the lines for assets in `.gitignore` of this PC, so nobody can offer what the project does not call an asset;
- is a kind that Windows or an engine runs by itself (`.exe`, `.dll`, `.bat`, `.cmd`, `.ps1`, `.lnk`, `.js`, `.vbs`, `.py`, `.scr`, `.msi` and about 30 more, in `records.cpp`), until the person of this PC allows that kind for the project.

These differ from PC to PC. Refusing the record for them would leave two states unequal for ever, and each meeting would send it again.

## Projects and the catalogue

The **catalogue** is the one of the project Assets3D (the owner, 2026-12-31): its finished models are shared as parts of the project, and a member downloads one model or a folder of it without the rest.

The host part is built (`catalogue.*`, `rules.*`, `Meeting::Share` and `TakeProject`). So is the page (`src/team_page/projects.*`): under **Projects** are first those without a folder here, and **Share this folder...** opens the form. The button of the view **Assets** opens the same form, or takes the folder for a project that somebody shares already. A clone is compared with the project by its first commit, and another one is refused and stays on the disk. Nothing opens the folder by itself, so it is not trusted until the person says so.

- **Share the assets of this project** asks who gets them: all, or persons. Each one **gets** or **gets and changes**. **Stop sharing** is for the PC where it is pressed: it sends nothing of the project any more, its files stay, and the others keep sharing.
- **The project itself comes by git**, with the login of each person. When a member opens a clone of a shared project, the editor knows it by its first commit and shows its assets under **Not here**. The page lists the shared projects with their address in git and **Clone...**, only for `https://` or ssh.
- **A folder without git**, such as finished models, is shared whole, and a member picks a folder of their own for it. Then all that is in it is an asset.
- **Parts of the folder:** who shares can say which parts are shared, each as a line of `.gitignore`: `Creatures/**/Final/` is every folder `Final` below `Creatures`, and `!*.blend` leaves something out, also below such a folder. `*` is all, for a folder without git. They are the same for everybody, and `.gitignore` says nothing then. Without parts it says what is an asset, as in [In the project](#in-the-project). Why: the catalogue ignores its models in the other lines of its `.gitignore`, so the part for assets cannot name them, and a list of folders would forget each new model. What is not in the parts is not read when it lies outside of the folder that they begin in. **Other parts later wait for a press on each PC**: until then the ones before count there, or somebody of the team could open the whole folder of another one from afar.
- **How the others hear of it:** who shares signs the name, address, parts and rights. Each PC keeps that in `catalogue.json` and gives it on, so it also comes while that PC is off. Who shared it first and the owners of the network may change it, and the last change counts. When two shared it without knowing of each other, the one of an owner counts.
- **Who has no right does not see it:** nothing of the project is sent there. When a right is taken away, that PC stops sharing it and its files stay. So an owner too changes only what is shared with them. **Not held:** who had a right once still gets the name and the rights when they change, or their PC would not know that it is over.
- **A folder of their own** has to be empty, or the person says that what is in it may go to the team. A whole disk, or a folder with all files of the user in it, is refused. A project without parts needs a clone.
- A clone is a folder that is not trusted, as any other one: its mods, tasks and servers do not start before the person says so.

## AI services of others

**Built:** the PC that lends (`src/nexthost/lend/lender.cpp`, and `src/nexthost/services/key_runs.cpp`, which asks the service): a right for each person and service, what counts, the history and the falls. And of who asks, what others lend, how much of it is used, and the own history (`lend/their_services.cpp`). The tools ask for it too (`services/team_keys.cpp`, `lend/borrow_keys.cpp`), and the page AI Services shows it. The page **Team** has it for who lends (`src/team_page/lent_services.cpp`): see [What the person sees](#what-the-person-sees). Limits, history and requests name their kind, such as `openai:image`.

Bia asks for a picture. Her host sends the request to the PC of Rui, and that PC asks the service with his key and gives back the file. The key never leaves his PC: no message has a place for it, and a reason of the service that repeats it is changed.

- **What can be lent:** services with a key or a credit in `src/nexthost/services`: OpenAI, OpenRouter, Kimi with a key, Meshy, Tripo, ElevenLabs, Jev. The terms of some of them do not clearly allow that a team uses one key. Nothing is lent to begin with, and the person whose key it is decides it with a press.
- **What cannot:** the logins of Claude Pro and Max, ChatGPT and Codex, Kimi and Grok, and the local router, which answers with such logins. Their terms, as found, do not let another person use the account, and a request that passes through the PC of its owner is still use by another person, so the network has no way for them.

| Operation | What it has of services |
|-----------|-------------------------|
| `team.lend` with `kind` | The limit of a day and a week for a person, in the unit of the kind. Both 0 takes it away. Only the person, with a press |
| `team.lending` | `mine.services`: `all` that can be lent, `people` with limit and use, and `now`. `services`: what others lend to this person, with `day` and `week` as [used, limit], `unit`, `isReady` and `why`, also while their PC is off |
| `team.lend-uses` | `services` with `lines` and `sums`. With `pc`, the own lines on that PC, when it lends a service |

**The request** is `lend-make` with the kind, the most that it takes, up to 4 pictures, and a file with the work of at most 1 MB. That file has fixed members, and one with a model, an address or a key is refused: the person who lends chose the model. The PC that lends counts again from the file what it can take. What another PC says that it lends is checked too: a thing with a wrong member changes nothing, and a kind that this version does not know is passed over.

**After a fall** the service is asked once at most. What had not gone out yet begins again. What was on its way fails with `may have been made` and counts with the most. A person who is taken out, a press on stop and the network turned off end a request in the same way: what went out is paid, so it counts, and its answer goes to nobody.

### For who asks

Built. Only the last point has no test of its own yet.

- The page AI Services has `Meshy of Rui` in the order, below the own services until Bia moves it. It has no key, no model and no limit there, because those are of Rui. The tool `services` lists it to a session that asks, with why it is not ready. It wakes no conversation and adds nothing to one but the note of an answer. The tools and their parameters stay as they are. The note of an answer names it: `Made by Meshy of Rui`.
- The host does not ask Bia before it, because it is not her money. She sees what she used, `12 of 20 today, 40 of 60 this week`, that his PC is off or why it is not ready, and once below the list: `Rui's PC sees what you ask for. It writes down that you asked, and not what.`
- Rui is off, or the limit is reached: the next service of the order, as with a credit that ended. A request that may have been made is not asked for again.
- A program of Bia with the [address on her PC](ai-services.md#programs-of-the-developer) can use it too. The listener of `local_http.cpp` stays on `127.0.0.1` on both PCs: nothing of it opens to the network.

### Limits

Rui sets them for each person and each service: a number for a day and a number for a week. Nothing is lent to begin with.

| Kind | Counted in | The page begins with |
|------|-----------|----------------------|
| Pictures, 3D models, voice, sounds | Things | 20, 5, 30 and 30 a day, three times that a week |
| Questions to a model | Tokens in and out, as the service tells them | 200 thousand a day, 600 thousand a week |
| Decisions | Decisions | 200 and 600 |

- Things and tokens and not money, because the price is not always known. A limit of money at the service is the sure one. That the page says so, with its link, is not built.
- The PC with the key counts, so nobody can change the number elsewhere. It counts before the request goes out, with the most that it can take, and corrects it with the answer. After a crash the larger number stays.
- A day begins at midnight of that PC, and a week on Monday. All PCs of a person count together. The limit of a week that Rui set for himself holds for both together. **Keep for me** (not built): when the service tells its balance, a number that is left for Rui.
- Setting a limit is the yes to pay. At most 4 requests of a person wait or run at once, apart from those of the graphics card. So the notice "this costs money" does not come up on his PC for these requests.

### The history

`team/<network>/uses/2026-12.lines` on the PC that lends, one line for each request: time, person, PC, service, kind, model, how many, tokens, cost as the service told it, seconds and how it ended. **Never** the prompt, the answer, a picture, or a name of a project or file. 12 months are kept.

The page shows a day, a week and a month by person and service, and the last 200 requests. Who lends sees their own services, each member sees their own use, and the owners get the sums of each day from every PC that is on (not built). A line is written when the other PC took the result, or after 24 hours. The same sums have the bytes of assets that each one gave and got.

### It does not disturb the PC that serves

It runs inside of the host, as a request of the person themselves does, and no conversation and no notice hears of it. Only a credit that ended is told to the person whose key it is.

| What | How |
|------|-----|
| No files, no project | The work, its pictures and the result are in the folder of the request, and go with it. No path of the member is used |
| The own work first | At most 2 requests of members at the same service, and the others wait |
| Network | `team.upload` is 5 MB/s together for PCs outside of the house, and requests go before assets. In the same house there is no limit |

## Hardware of others

A member makes a 3D model with the [3D script](remote-machines.md#the-own-3d-script) that the person of another PC named there: `Our 3D on STUDIO-02`. **Built:** the PC that lends (`src/nexthost/lend/`): the limits, what counts, the history, what it does with a request, and the operations `team.lend`, `team.lend-away`, `team.lend-stop`, `team.lending` and `team.lend-uses`. And the PC that asks (`borrower.cpp` there), for the service `Our 3D of the team`, with `team.lend-cancel`, by which the person gives up what they asked for. And the page: **Graphics card** of the page **Team** (below).

- **Nobody sends a program, an argument, a path or a workflow,** because that would be running code on the PC of somebody else. Only words, or 1 to 4 pictures whose kind and size the PC that lends checks.
- **Nothing is lent to begin with.** Only the person at the PC that lends gives it, with a press, and for each person a limit in minutes of the card for a day and a week. A day has at least the minutes that one run can take.
- All PCs of a person count together, on the PC that lends. A request counts with the most that it can take from when it is taken, and with its true minutes from the moment when it ends, fails or is refused, also while the other PC did not take the result yet. After a crash the larger number stays. A run over midnight counts on both days until it ends, and then on the day on which it began. What never came on the card takes no minutes.
- A day begins at midnight of that PC, and a week on Monday. At most 4 requests of a person wait or run at once. Of those that ended the last 20 stay until the other PC took the result, for at most 24 hours.
- One run at a time: the own work first, and the others wait and see their place. Windows cannot give a program a part of a graphics card, so it is all or nothing.
- **Only while I am away** (on) begins after 10 minutes without mouse and keyboard. When the person comes back the run that goes on is finished, or ended with a press.
- **A right that is taken away,** or a smaller limit, refuses what waits, and the run on the card is finished. It is ended when the person is taken out of the team, when the script is turned off, and when the network is off or left, also when the host starts like that.
- **The other PC says words of ours only:** `waits` with its place, `runs` with its minutes, `done` with the end, hash and size of each file, or why not. What the script said is not told, because it can name a path. The messages are in `src/nexthost/lend/lender.cpp`.
- **Which PC is asked:** one that is on, takes that many pictures and has minutes left for one more run. First those that do not wait until their person is away, then the one with the fewest before it. When none can, the reason names the PC.
- **The PC that asks believes nothing:** 1 to 50 files of together at most 1 GB, with an end that a script can give, and room on the disk, or nothing is fetched. The names are its own. A reason that the other PC gives is cut at 200 letters and quoted as what that PC said. Words that are not as they should be, or of another PC than the one that was asked, are ignored.
- **It gives up** after 10 minutes without a first answer, after 24 hours, when that PC is not in the team any more, and when the network is turned off. What is here whole by then still goes into the project, also after a start of the host, but not when this PC leaves the team, because its folder goes. While that PC is off it waits. It costs no tokens: how far it is only comes to who looks.

**On the disk of the PC that asks,** in `team/<network>/`: `asked.json` has the requests that are open, written before anything is said, so that a fall of the host makes nothing twice, and what the other PC may forget, until it says that it did (at most 2 days). The pictures and the files that come are in `asked/<id>/` until the project has the files.

**On the disk of the PC that lends,** in `team/<network>/`: `lend.json` has the rights and the requests that are open, with their words until they begin. Pictures on their way are in `lent/<number>/` until the run begins. The folder of the run has what it was given and what it made, and goes when the other PC took it. `uses/2027-03.lines` has one line for each request that is over, written once: time, id, person, PC, kind, minutes and how it ended. **Never** words, pictures, results, or a name of a project or file. 12 months are kept. Who lends sees all lines, and each member their own.

**A picture and a model are not assets.** An asset can be fetched by everybody who has a right to its project. What goes between two PCs for a request must not be. So their offers and downloads name only the other PC of the request (`to`, see `link/README.md`).

## What the person sees

Command **Team**, a tab of the editor, `src/team_page/`:

```
Team  Studio North                         ● 4 of 5 PCs on      [Code for a new member]
  Caio, on CAIO-NOTE, wants to enter. Number on his screen: 418 205  [Let in] [Another PC of...] [No]
People    Rui (owner)     ● direct               Bia (second owner)  ▲ through the server, slower
          Caio            ○ off since 18:40      [AI and limits] [Take out]
Assets    Castle    ● all 1,204 here             3 are behind        [Look...]
          Tower     ▲ 2 only on Bia's PC, off since 18:40
Projects  Bridge, of Bia   2.1 GB                                    [Download...]
Lent      Meshy to Bia     12 of 20 today, 40 of 60 this week        [Stop lending]
```

There now is the part of the people: entering with a code, making a network, who wants to enter, and the persons with their PCs, one line for each. Between them are **Projects**, **AI services** and **Graphics card**.

- A button that just came or moved can be pressed only after 0.7 seconds: a click that was meant for something else is no answer.
- A program cannot take a picture of the page or press on it, and the names are not in what it reads of the window. A mod runs inside of the window, so it can read them, and its press counts for nothing.
- It costs no tokens: nothing of it goes to a conversation.
- **AI services** (`src/team_page/lent_services.*`) has a part for each person, with a line for each service that they may use: `12 of 20 pictures today, 40 of 60 this week`, in another colour when it is used up. **Lend...** has the services that they do not get yet, with the limits that [the page begins with](#limits), and the pencil changes them or has **Stop lending**. One that is not ready says why, once above the persons and not at each of them. What somebody used this week and may not use any more stays there without a pencil.
- Under it is what runs or waits now, each with person, PC, service and **Stop...**, which asks first. It is not there while a form is open, because what comes and goes would move the page under who types. Then what others lend to this person, by PC.
- **History...** of the services has the sums of a day, a week and a month by person and service, for everybody or one person, and the newest 200 lines with model, amount, tokens, cost and how it ended. Of a PC of others it has the own use, without sums.
- **Graphics card** (`src/team_page/lending.*`) is what this PC lends, and what others lend to it. Without a 3D script there is one line and a button that opens **AI Services**. With one, each person has a line with what they used of their limit, and **Change...**: minutes for a day and a week, which begin at 60 and 180, or **Nothing**. A day under the minutes of one run is not sent.
- Under it: **Only while I am away**, what is on the card and what waits, each with since when and with **Stop...**, and the PCs that lend to this one with the minutes left and if it is free. What this person asked for has **Stop...** too. Both ask first.
- **History...** has the newest 200 lines and the sums of each person for a day, a week and a month. Of a PC of others it has only the own use, without sums, and it can be read only while that PC is on.
- It says nowhere what was asked for, because the host does not give it. The list is asked for once a second and a history each 10 seconds, only while the page is drawn.
- **Look...** opens **Assets**, a view at the left as Source Control is, with a number on its icon of what waits for the person. At its top is how much is shared, with a menu: **Copy the number of the project**, and **Stop sharing...**, which asks first and is for this PC only: the files stay, and the others keep sharing. Groups: **Newer in the team**, **Not on this PC**, **Changed by both**, **Deleted in the team**, **Renamed in the team**, **Changed only here**. Lines are in folders, and each has the file, who, when, the size and from how many PCs it can come. **Download** is on a line, a folder, a group and all. A line on which the person has to decide has buttons for it, and **Delete for all...** is in the menu of a line. Pictures of mine and theirs side by side are not built.
- The explorer marks the same files and folders with an icon and a colour, whose words are in the hint, and has **Download** in their menu. **Delete** in the explorer asks when it is about assets that the team shares and this person may change the project: **Only on this PC** (they stay in the team, and are **Not here** after it) or **Delete for the team** (the others see them under **Deleted in the team**, and nothing leaves their disk before they press). The question says how many assets it is about, how many of them are not here and how many are newer in the team. What is here goes to the Recycle Bin both ways, and so do the other files of a folder. An asset that changed after the question, that two people changed or that somebody renamed is not deleted for the team and stays here, and a notice names it with the reason. Only a press of the person deletes for the team: not Enter, no agent and no mod. In all other cases, such as the network off or a folder that is only a part of the shared one, the question is only about this PC. `team.assets` has `in` for this, which gives the lines of one asset or of one folder.
- The view costs no tokens: nothing of it goes to a conversation, wakes one or keeps one waiting.
- The status bar has **Team** only when it matters: somebody knocks, a download runs, assets are behind, both sides changed one.
- Taking out asks: `Take Caio out? His PCs reach nobody from now on. What he downloaded stays with him.` Enter and Escape are no.
- **Only the person presses.** The operations `team.*` are of a window, not of a session, the bar or a mod, with the number of the press that the import of keys has. `window_input` is refused on the page, and its buttons are off while an agent has the mouse. `set_settings` refuses `team.*`.
- Names of others are cut at 60 letters, have no control characters, and never go to a conversation, except the name of who lends in the note of an answer.

Settings: `team.enabled`, off until it is proven, needs `host.enabled`. `team.stays` is on. `team.upload` is 5 MB/s to PCs outside of the house, 0 for no limit.

## Threats

| Threat | What holds, and what does not |
|--------|-------------------------------|
| Somebody finds the address of the server | The relay takes only keys of members. The door gives nothing without the letters of a code |
| The server is taken over | It can stop the network, and sees the [table above](#what-the-server-sees). It cannot read, enter or add a member. **Not held:** it can show two lists to two parts of the team when an owner signed two changes for one number. It is seen when those PCs talk |
| A code that leaked | It opens nothing. **Not held:** it can fill the 20 open knocks until **New code** |
| The password of the server is stolen | It enters no other network. **Not held:** it can fill the 20 networks, and make the relay start again by taking keys out of its own |
| The door is killed in the 60 s before its signal to the relay | **Not held:** a PC taken out in that time stays on the relay until the relay starts again. The other PCs refuse it |
| A member without a right to a project, or whose right was taken away, asks for a file whose id they know | The PC that has it gives it only to the PCs that the offer names, and answers as if it was not there. **Not held:** what they got before stays with them |
| A member who means harm | Can offer bad assets: the signature says who, and nothing is replaced or deleted on a PC before its person presses. Can use up what was lent, up to the limit |
| An asset that attacks the program that opens it, such as scripts in a `.blend` | **Not held.** Only kinds that run by themselves are refused |
| A program on the PC of a member | **Not held.** It has the rights of the person, so it can be that PC. The same as with the keys of the services |
| Too much data | Limits on a line, on open streams, on records (200 thousand for a project) and on knocks. A size is checked against the disk before a byte is written |

## Steps

Each is the work of one agent. A step begins when those that it names are done. The code of Rust is in `link/` (a workspace: `chain`, `nextlink`, `nextdoor`), built by `cargo` with a fixed `Cargo.lock` into `zig-out/`.

**Tests with several computers on one:** `tests/team.py` starts a `nextdoor` and an `iroh-relay` on `127.0.0.1` and N hosts, each with its own `--store`, a project and an owner process, all in `zig-out/tests/`. There is no clock that a test moves: who waits for the 30 s of the door waits for them. Nothing leaves the computer. The AI is `tests/fake_services.py`.

| # | Step | Files | Done when |
|---|------|-------|-----------|
| 1 | **Chain and link** | `link/chain/`, `link/nextlink/`, `build.zig`, `docs/decisions/0009-iroh-for-the-team.md` | Two processes with a chain talk, a third key is refused before its first line is read. Tests of the chain: wrong signer, missing number, shorter chain, takes over |
| 2 | **Server** (1) | `link/nextdoor/`, `docs/team-server.md` | A real server lets two PCs in different houses talk, with direct ways refused too. A key that was taken out is refused by the relay. Memory and traffic are written down |
| 3 | **Network in the host** (1, 2) | `src/nexthost/team/{team,members,link}.*`, `part.h` (`IsNeeded`), `host_copy.*`, `tests/team.py`, `tests/test_team.py` | Code, knock, yes, no, second owner, takes over, and every line of the table "Taking somebody out", with 4 hosts. `nextlink` is killed and comes back |
| 4 | **Page** (3) | `src/team_page/`, the status bar, `settings/` | The owner makes a network and lets in a second PC with the mouse alone. An agent and a mod can press nothing |
| 5 | **Pieces** (1) | `link/nextlink/src/pieces/` | 3 PCs get 2 GB from one, and it sends less than 1.6 times the size. Killed in the middle: only what is missing comes. One wrong byte is found. Memory stays under 200 MB. **Done.** Measured on one PC, 2 GB without a limit: 96 MB/s to one PC, 135 MB/s to each of three at once, the first one sent 1.09 times the size, at most 35 MB of memory in a process, and the file is hashed in 1.3 s. Two houses and a real modem were not tried |
| 6 | **State** (3) | `src/nexthost/team/{state,records,projects}.*`, `tests/test_team_state.py`, `tests/test_team_projects.py` | 5 states that get random changes in random order end equal, 10 thousand times. 100 thousand records meet in under 2 s. **Done:** 1.0 s on a computer with nothing else to do, and up to 4 s beside other programs; the test looks that ten times as many do not take 35 times as long. Not called by the host yet |
| 7 | **Files of the project** (5, 6) | `src/nexthost/team/{places,replace,look}.*`, `tests/test_team_assets.py` | Each line of the tables "Putting it in its place" and "Only the current version", each refused path, a full disk, a kill at each step. **No file is replaced without a press, and no change made here is lost** |
| 8 | **git and the view Assets** (4, 7) | `src/team_page/assets.*`, `src/nexthost/team/rules.*`, the explorer | A project with 1 GB leaves git, and a second PC clones it, sees what is not here and gets one file, one folder and all with a press. A change on one PC is marked on the other and no file moves. A change on both sides is answered with each of the 3 buttons. The pull that takes the assets out of git loses no file |
| 9 | **Shared projects and the catalogue** (8) | `src/nexthost/team/catalogue.*`, `src/team_page/projects.*` | A clone is known by its first commit. A folder without git is shared. Who has no right does not see the project |
| 10 | **Lending** (3), now of the 3D script only. The PC that lends, the one that asks and the page are done | `src/nexthost/lend/`, `tests/test_lend_limits.py`, `tests/test_team_lend.py`, `tests/test_team_borrow.py`, `tests/test_team_lend_page.py` | Limits of a day and a week hold with 2 PCs of a person at once and after a kill. No prompt and no key is in any file. With 50 requests waiting, a window keeps its frames |
| 11 | **Borrowing** (4, 10) | `services/member.cpp`, `src/services_page/`, `src/team_page/{limits,uses}.*` | `generate_image` of Bia gives the file by the key of Rui, falls to the next service at the limit, and nothing is made twice when the connection breaks |
| 12 | **Hardware** (11) | `src/nexthost/lend/local_maker.*`, `src/team_page/hardware.*` | A stand-in program makes a model for another PC, waits while the person is there, and one that hangs is let go |

1, then 2 and 5 beside each other, then 3, then 4, 6 and 10. The owner can use the network after 4, assets after 8 and AI after 11.

**Step 2, what is built:** `link/nextdoor/`, `link/door-talk/` with the program `door-say` to try a server by hand, and [docs/team-server.md](../team-server.md). The Linux program is not built. No true server ran it, so the systemd files, the certificate, two houses, memory and traffic are not tried.

**Proven by a trial on one PC (2026-12-31, iroh 1.7.0, 25 checks):** a stranger is refused before a line of ours is read; a removal closes the connection in under 7 ms; one PC gives about 145 MB/s, two about 210, the relay about 105; memory under 14 MB; `nextlink.exe` has 9.8 MB. **Not proven:** the way through the modems of two houses, and if Windows asks about the firewall when `nextlink` listens for other PCs, and if a direct way works after **Cancel**.

## Risks

- **There is one copy of the truth, and it is on PCs that are switched off.** With 2 persons and one dead disk an asset can be gone. One PC of the team that stays on, with every project, takes most of this away.
- **No way back from a download.** What it replaces is gone, unless another PC still has the one before. Nobody is hurt by a bad save before they press.
- **PCs drift apart.** Who never presses works with old assets. The number on the icon is the only push.
- **Two languages.** A build needs Rust, and iroh changes: its version is fixed and raised on purpose, on the PCs and the server.

## Questions for the owner

1. **Which server?** There is one already (31/12); its name is missing. It needs Linux, a public address, a name in a domain, and open ports 443, 8443 (TCP) and 7842 (UDP). What traffic does it have for a month?
2. **Does one PC stay on all the time?** With one, nobody waits for a file whose person is asleep.
3. **Which program makes the 3D models on your cards today?** Step 12 is written for that one.
