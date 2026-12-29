"""Stands for gh and glab in the tests, so that no test talks to a server. The editor calls it as

    python -X utf8 fake_forge.py gh|glab <arguments>

The variable FAKE_FORGE names a folder with worlds.json, a list of worlds. The first question about the open requests of a
server is answered from the first world, the next one from the second, and so on; the last world stays. A world has

    servers   by host: program (gh or glab), login (True, or why it fails), repositories, and trouble: "offline", "garbage",
              "shape" (valid JSON of another form), or the seconds that each answer about requests takes
    pulls     repository (host/path), number, title, author, branch, target, commit, updated, draft, checks, merge, body, diff,
              counts (files, added and removed lines, when the server knows of more than the diff has), files (by path, all those of the
              commit), then (what of these is another one after the diff was read once, or as often as `reads` says), refuses (from which
              comment on they are refused, with the words of `refusal`), slow (seconds for a comment), late (from which
              comment on they come only after 30 seconds)
              For the approval and the merge: needs (approvals that the rules want), own (the person wrote it), permission, ways and way
              (those that the repository allows, and the usual one), queue (it has a merge queue), refused (who may not do it: the words
              by deed), suites (what GitHub knows of the workflows beside the checks: app, status, conclusion and number of checks),
              message (of the last commit), wants (the checks that the target branch wants), opinions (of others, in GitHub), lacks (the
              words of the server, which leaves out the checks then), before and after (by deed, what of these is another one when the server takes it, or after that), breaks (by
              deed: "lost" when the server does it and the connection ends, "slow" when it does it and answers after 30 seconds)

Each call is a line of calls.jsonl, and each comment that was sent is a line of sent.jsonl. What was approved, taken back, put in the
queue or merged is a line of done.jsonl, and the server remembers it. Whatever else would change something is refused.
"""
import io
import json
import os
from pathlib import Path
import re
import sys
import time
from urllib.parse import quote, unquote
import zipfile

FOLDER = Path(os.environ["FAKE_FORGE"])
CALLS, SENT, DONE = FOLDER / "calls.jsonl", FOLDER / "sent.jsonl", FOLDER / "done.jsonl"
PERSON = "someone"
COST_OF_PROJECT, MOST_COST = 28, 250  # what a project with 50 merge requests costs at gitlab.com, and what it allows
REST_PAGE = 100


def fail(text, code=1):
    print(text, file=sys.stderr)
    sys.exit(code)


def lock_alone(file, is_held=True):
    """Holds a byte of the file, or lets it go. Raises an OSError while another program has it."""
    if os.name == "nt":
        import msvcrt
        file.seek(1 << 30)
        msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK if is_held else msvcrt.LK_UNLCK, 1)
    else:
        import fcntl
        fcntl.lockf(file, fcntl.LOCK_EX | fcntl.LOCK_NB if is_held else fcntl.LOCK_UN, 1, 1 << 30)


def append(file, value):
    """Writes a line. The editor asks for several things at once, and two programs that add to a file of Windows at the same moment
    write over each other, so one waits for the other. The lock is on a byte far behind the text, which stays free to read."""
    with file.open("a", encoding="utf-8") as out, file.open("rb+") as lock:
        while True:
            try:
                lock_alone(lock)
                break
            except (BlockingIOError, PermissionError):
                time.sleep(0.005)
        out.write(json.dumps(value) + "\n")
        out.flush()
        lock_alone(lock, False)


def lines(file):
    return [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []


def calls():
    return lines(CALLS)


def done(pull):
    """What the server did with this one, in order, and what it refused because of another commit."""
    return [each for each in lines(DONE) if each["pull"] == f"{pull['repository']}#{pull['number']}"]


def is_list(call):
    return any(each.startswith("query=") and ("pullRequests(" in each or "mergeRequests(" in each) for each in call)


def value_of(arguments, name):
    return arguments[arguments.index(name) + 1] if name in arguments else ""


def world_of(host):
    worlds = json.loads((FOLDER / "worlds.json").read_text(encoding="utf-8"))
    asked = sum(is_list(call) and value_of(call, "--hostname") == host for call in calls())  # this one is there already
    return worlds[min(max(asked - 1, 0), len(worlds) - 1)] if host else worlds[0]


def as_of_now(pull, now=0):
    """Somebody can send a commit while the editor reads. `now` is 1 in the answer with the changes, which is in the calls already."""
    path = pull["repository"].partition("/")[2]
    places = (f"repos/{path}/pulls/{pull['number']}", f"projects/{quote(path, safe='')}/merge_requests/{pull['number']}/raw_diffs")
    reads = sum(len(call) > 4 and call[4] in places for call in calls()) - now
    for each in done(pull):
        pull = {**pull, **pull.get("before", {}).get(each["deed"], {}), **({} if each.get("isRefused") else pull.get("after", {}).get(each["deed"], {}))}
    return {**pull, **pull["then"]} if "then" in pull and reads >= pull.get("reads", 1) else pull


def approval_of(pull):
    """The one of the person that stands now, and its place among all that they gave."""
    given = [(place, each) for place, each in enumerate(done(pull), 1) if each["deed"] in ("approve", "take back") and not each.get("isRefused")]
    return given[-1] if given and given[-1][1]["deed"] == "approve" else None


def is_merged(pull):
    return pull.get("merged", False) or any(each["deed"] == "merge" and not each.get("isRefused") for each in done(pull))


def lacks_approval(pull):
    return pull.get("needs", 0) > (approval_of(pull) is not None)


def counts_of(pull):
    diff = pull.get("diff", "").splitlines()
    parts = re.findall(r"(?m)^@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@.*$", pull.get("diff", ""))
    same = sum(line.startswith(" ") for line in diff)
    before, after = (sum(int(part[side] or 1) for part in parts) for side in (0, 1))
    return pull.get("counts") or [sum(line.startswith("diff --git ") for line in diff), after - same, before - same]


def github(pull, question):
    files, added, removed = counts_of(pull)
    node = {"number": pull["number"], "title": pull["title"], "url": f"https://{pull['repository']}/pull/{pull['number']}", "isDraft": pull.get("draft", False),
            "author": {"login": pull["author"]}, "headRefName": pull["branch"], "baseRefName": pull["target"], "headRefOid": pull["commit"], "updatedAt": pull["updated"],
            "mergeStateStatus": pull.get("merge", "CLEAN"),
            "commits": {"nodes": [{"commit": {"statusCheckRollup": {"state": pull["checks"]} if pull.get("checks") and "lacks" not in pull else None}}]}, "body": pull.get("body", ""),
            "changedFiles": files, "additions": added, "deletions": removed}
    node["reviews"] = {"nodes": [{"viewerDidAuthor": True, "state": "COMMENTED", "body": each["body"], "commit": {"oid": each["commit_id"]},
                                  "comments": {"totalCount": len(each["comments"]), "nodes": [{"path": one["path"], "body": one["body"]} for one in each["comments"]]}}
                                 for each in lines(SENT) if each["address"].endswith(f"/pulls/{pull['number']}/reviews")]}
    node["suites"] = {"nodes": [{"commit": {"message": pull.get("message", "Work"), "checkSuites": {"nodes": [
        {"app": {"slug": app}, "status": state, "conclusion": conclusion, "checkRuns": {"totalCount": count}} for app, state, conclusion, count in pull.get("suites", [])]}}}]}
    node["baseRef"] = {"refUpdateRule": {"requiredStatusCheckContexts": pull["wants"]} if "wants" in pull else None}
    node["latestOpinionatedReviews"] = {"nodes": [{"state": each} for each in pull.get("opinions", [])]}
    ways, approval = pull.get("ways", ["MERGE", "SQUASH"]), approval_of(pull)
    if lacks_approval(pull):
        node["mergeStateStatus"] = "BLOCKED"
    node.update({"id": f"PR_{pull['number']}", "state": "MERGED" if is_merged(pull) else "CLOSED" if pull.get("closed") else "OPEN", "viewerDidAuthor": pull.get("own", False),
                 "reviewDecision": "REVIEW_REQUIRED" if lacks_approval(pull) else pull.get("decision"), "isMergeQueueEnabled": pull.get("queue", False),
                 "isInMergeQueue": pull.get("queued", any(each["deed"] == "queue" and not each.get("isRefused") for each in done(pull))),
                 "viewerLatestReview": {"id": f"PRR_{approval[0]}", "state": "APPROVED", "commit": {"oid": approval[1]["commit"]}} if approval else None,
                 "repository": {"viewerPermission": pull.get("permission", "WRITE"), "viewerDefaultMergeMethod": pull.get("way", "SQUASH"),
                                "mergeCommitAllowed": "MERGE" in ways, "squashMergeAllowed": "SQUASH" in ways, "rebaseMergeAllowed": "REBASE" in ways}})
    return {name: value for name, value in node.items() if re.search(rf"\b{name}\b", question)}


def gitlab(pull, question):
    files, added, removed = counts_of(pull)
    node = {"iid": str(pull["number"]), "title": pull["title"], "webUrl": f"https://{pull['repository']}/-/merge_requests/{pull['number']}", "draft": pull.get("draft", False),
            "author": {"username": pull["author"]}, "sourceBranch": pull["branch"], "targetBranch": pull["target"], "diffHeadSha": pull["commit"], "updatedAt": pull["updated"],
            "detailedMergeStatus": pull.get("merge", "MERGEABLE"), "headPipeline": {"status": pull["checks"]} if pull.get("checks") and "lacks" not in pull else None, "description": pull.get("body", ""),
            "diffStatsSummary": {"fileCount": files, "additions": added, "deletions": removed}, "diffRefs": {"baseSha": "b0" * 20, "startSha": "50" * 20}}
    may = pull.get("permission", "WRITE") == "WRITE"
    if lacks_approval(pull):
        node["detailedMergeStatus"] = "NOT_APPROVED"
    node.update({"state": "merged" if is_merged(pull) else "closed" if pull.get("closed") else "opened", "userPermissions": {"canMerge": may, "canApprove": may and not pull.get("own") and not approval_of(pull)},
                 "approvedBy": {"nodes": [{"username": PERSON}] if approval_of(pull) else []}})
    return {name: value for name, value in node.items() if re.search(rf"\b{name}\b", question)}


def do(program, pull, deed, commit, **more):
    """Does it only as the server may, and writes it down."""
    def write(**result):
        append(DONE, {"pull": f"{pull['repository']}#{pull['number']}", "deed": deed, "commit": commit, **result})

    if deed in pull.get("before", {}):
        pull = {**pull, **pull["before"][deed]}
    if words := pull.get("refused", {}).get(deed):
        fail(f"{program}: {words}")
    if is_merged(pull) or pull.get("draft") or pull.get("closed"):
        fail(f"{program}: Method Not Allowed (HTTP 405)")
    is_strict = deed in ("merge", "queue") or program == "glab" and deed == "approve"
    if is_strict and commit != pull["commit"]:
        write(isRefused=True)
        fail(f"{program}: Head branch was modified. Review and try the merge again. (HTTP 409)")
    if deed in ("merge", "queue") and (lacks_approval(pull) or pull.get("checks") not in (None, "SUCCESS")):
        fail(f"{program}: Method Not Allowed (HTTP 405)")
    if deed == "approve" and pull.get("own"):
        fail(f"{program}: Can not approve your own pull request (HTTP 422)")
    write(**more)
    trouble = pull.get("breaks", {}).get(deed)
    if trouble == "slow":
        time.sleep(30)
    if trouble:
        fail("unexpected EOF")


def mutate(host, world, question):
    """The changes that only GraphQL has."""
    pulls = [as_of_now(each) for each in world["pulls"] if each["repository"].startswith(host + "/")]
    if found := re.fullmatch(r'mutation\{enqueuePullRequest\(input:\{pullRequestId:"PR_(\d+)",expectedHeadOid:"(\w+)"\}\)\{mergeQueueEntry\{id\}\}\}', question):
        do("gh", next(each for each in pulls if each["number"] == int(found[1])), "queue", found[2])
        print(json.dumps({"data": {"enqueuePullRequest": {"mergeQueueEntry": {"id": "MQE_1"}}}}))
    elif found := re.fullmatch(r'mutation\{dismissPullRequestReview\(input:\{pullRequestReviewId:"PRR_(\d+)",message:"[^"]+"\}\)\{pullRequestReview\{state\}\}\}', question):
        pull = next(each for each in pulls if (approval := approval_of(each)) and approval[0] == int(found[1]))
        if words := pull.get("refused", {}).get("take back"):
            print(json.dumps({"data": {"dismissPullRequestReview": None}, "errors": [{"message": words}]}))
            fail(f"gh: {words}")
        do("gh", pull, "take back", "")
        print(json.dumps({"data": {"dismissPullRequestReview": {"pullRequestReview": {"state": "DISMISSED"}}}}))
    else:
        fail(f"gh: this change is not known here: {question}")


def graphql(program, host, server, world, question):
    if program == "gh" and question.startswith("mutation{"):
        mutate(host, world, question)
        return
    is_gitlab = program == "glab"
    form = r'(r\d+):project\(fullPath:"([^"]+)"\)' if is_gitlab else r'(r\d+):repository\(owner:"([^"]+)",name:"([^"]+)"\)'
    asked = [(each[1], "/".join(each.groups()[1:])) for each in re.finditer(form, question)]
    if not asked or question.count("{") != question.count("}"):
        fail(f"{program}: the question was not understood: {question}")
    if is_gitlab and len(asked) * COST_OF_PROJECT > MOST_COST and is_list(["query=" + question]):
        print(json.dumps({"errors": [{"message": "Query has complexity of more than 250, which exceeds max complexity of 250"}]}))
        fail("glab: Query exceeds max complexity of 250")
    data, errors = {}, []
    if is_gitlab and "currentUser{username}" in question:
        data["currentUser"] = {"username": PERSON}
    if "rateLimit" in question:
        data["rateLimit"] = {"limit": 5000, "remaining": server.get("remaining", 4990), "resetAt": server.get("reset", "2030-01-01T00:00:00Z")}
    node, one, many = (gitlab, "mergeRequest", "mergeRequests") if is_gitlab else (github, "pullRequest", "pullRequests")
    for name, path in asked:
        if path not in server["repositories"]:
            data[name] = None
            errors.append({"type": "NOT_FOUND", "message": f"Could not resolve to a Repository with the name '{path}'."})
            continue
        pulls = [as_of_now(each) for each in world["pulls"] if each["repository"] == f"{host}/{path}"]
        if number := re.search(rf'\b{one}\((?:number:|iid:")(\d+)', question):
            data[name] = {one: next((node(each, question) for each in pulls if each["number"] == int(number[1])), None)}
            errors += [{"type": "FORBIDDEN", "message": each["lacks"]} for each in pulls if each["number"] == int(number[1]) and "lacks" in each]
        else:
            ready = [each for each in pulls if not (is_gitlab and each.get("draft")) and not is_merged(each) and not each.get("closed")]  # GitHub cannot leave the drafts out
            data[name] = {many: {"nodes": [node(each, question) for each in ready]}}
    print(json.dumps({"data": data, **({"errors": errors} if errors else {})}))
    if errors and not is_gitlab:
        fail(f"gh: {errors[0]['message']}")


def rest(program, host, server, world, address):
    if found := re.fullmatch(r"(?:user/repos|projects)\?.*per_page=(\d+)&page=(\d+)", address):
        size, page = int(found[1]), int(found[2])
        assert size == REST_PAGE
        field = "path_with_namespace" if program == "glab" else "full_name"
        print(json.dumps([{field: each, "archived": False} for each in server["repositories"][(page - 1) * size:page * size]]))
        return
    if found := re.fullmatch(r"projects/([^/]+)/repository/archive\.zip\?sha=(\w+)" if program == "glab" else r"repos/(.+)/zipball/(\w+)", address):
        files = next((each.get("files") for each in world["pulls"] if each["repository"] == f"{host}/{unquote(found[1])}" and each["commit"] == found[2]), None)
        if files is None:
            fail(f"{program}: Not Found (HTTP 404)")
        whole = io.BytesIO()
        with zipfile.ZipFile(whole, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, text in files.items():
                archive.writestr("site-" + found[2] + "/" + name, text)
        sys.stdout.buffer.write(whole.getvalue())
        return
    if found := re.fullmatch(r"(projects/[^/]+/merge_requests/\d+)/notes\?sort=desc&per_page=100", address):
        print(json.dumps([{"body": each["body"], "position": each.get("position")} for each in reversed(lines(SENT)) if each["address"] == found[1] + "/discussions"]))
        return
    found = re.fullmatch(r"projects/([^/]+)/merge_requests/(\d+)/raw_diffs" if program == "glab" else r"repos/(.+)/pulls/(\d+)", address)
    pull = found and next((each for each in world["pulls"] if each["repository"] == f"{host}/{unquote(found[1])}" and each["number"] == int(found[2])), None)
    if not pull:
        fail(f"{program}: Not Found (HTTP 404)")
    sys.stdout.write(as_of_now(pull, 1).get("diff", ""))


def change(program, host, world, method, address):
    """Approves, takes back or merges. False when it is none of these."""
    form = r"projects/([^/]+)/merge_requests/(\d+)/(approve|unapprove|merge)" if program == "glab" else r"repos/(.+)/pulls/(\d+)/(reviews|merge)"
    found = re.fullmatch(form, address)
    if not found:
        return False
    deed = {"approve": "approve", "reviews": "approve", "unapprove": "take back", "merge": "merge"}[found[3]]
    said = json.loads(sys.stdin.buffer.read())
    pull = next((as_of_now(each) for each in world["pulls"] if each["repository"] == f"{host}/{unquote(found[1])}" and each["number"] == int(found[2])), None)
    if not pull:
        fail(f"{program}: Not Found (HTTP 404)")
    if found[3] == "reviews" and said.get("event") == "COMMENT":
        send(program, host, world, address, said)
        return True
    allowed = {("gh", "approve"): {"commit_id", "event"}, ("gh", "merge"): {"sha", "merge_method"}, ("glab", "approve"): {"sha"}, ("glab", "merge"): {"sha"}, ("glab", "take back"): set()}
    if set(said) != allowed[program, deed] or method != ("PUT" if deed == "merge" else "POST") or said.get("event", "APPROVE") != "APPROVE":
        fail(f"{program}: Unprocessable Entity (HTTP 422)")
    if deed == "merge" and program == "gh" and (said["merge_method"].upper() not in pull.get("ways", ["MERGE", "SQUASH"]) or pull.get("queue")):
        fail("gh: This way to merge is not allowed on this repository (HTTP 405)")
    do(program, pull, deed, said.get("sha") or said.get("commit_id", ""), **({"way": said["merge_method"]} if "merge_method" in said else {}))
    print(json.dumps({"merged": True, "sha": "ee" * 20} if deed == "merge" and program == "gh" else {"state": "merged" if deed == "merge" else "opened"}))
    return True


def send(program, host, world, address, said):
    """Takes a comment as the server does: only on a line that is in the changes, and only in the form that it knows."""
    found = re.fullmatch(r"projects/([^/]+)/merge_requests/(\d+)/discussions" if program == "glab" else r"repos/(.+)/pulls/(\d+)/reviews", address)
    pull = found and next((each for each in world["pulls"] if each["repository"] == f"{host}/{unquote(found[1])}" and each["number"] == int(found[2])), None)
    if not pull:
        fail(f"{program}: Not Found (HTTP 404)")
    before = len(SENT.read_text(encoding="utf-8").splitlines()) if SENT.exists() else 0
    if before >= pull.get("refuses", 1000):
        fail(f"{program}: {pull.get('refusal', 'Validation Failed (HTTP 422)')}")
    if program == "gh" and (set(said) != {"commit_id", "event", "body", "comments"} or said["event"] != "COMMENT" or not said["body"] or any(set(each) != {"path", "line", "side", "body"} for each in said["comments"])):
        fail("gh: Unprocessable Entity (HTTP 422)")
    if program == "glab" and (not said["body"] or ("position" in said and not {"base_sha", "start_sha", "head_sha", "new_path", "old_path", "new_line"} <= set(said["position"]))):
        fail("glab: 400 Bad request (HTTP 400)")
    if before >= pull.get("late", 1000):
        time.sleep(30)  # the window closes before this one is there
    append(SENT, {"address": address, **said})
    time.sleep(pull.get("slow", 0))
    print("{}")


def status(program, world):
    servers = {host: server for host, server in world["servers"].items() if server["program"] == program}
    if program == "gh":
        hosts = {host: [{"state": "success", "active": True, "host": host, "login": "someone"} if server["login"] is True else {"state": "error", "error": server["login"], "active": True, "host": host, "login": "someone"}]
                 for host, server in servers.items()}
        print(json.dumps({"hosts": hosts}))
        return
    if not servers:
        fail("no GitLab instances have been authenticated with glab; run `glab auth login` to authenticate")
    for host, server in servers.items():
        print(host, file=sys.stderr)
        print(f"  \u2713 Logged in to {host} as someone (keyring)" if server["login"] is True else f"  x {host}: API call failed: {server['login']}", file=sys.stderr)
        print("  \u2713 REST API Endpoint: https://" + host + "/api/v4/", file=sys.stderr)
    if any(server["login"] is not True for server in servers.values()):
        fail("\nx could not authenticate to one or more of the configured GitLab instances")


def main():
    program, *arguments = sys.argv[1:]
    append(CALLS, [program, *arguments])
    host = value_of(arguments, "--hostname")
    world = world_of(host)
    if arguments in (["auth", "status", "--json", "hosts"], ["auth", "status", "--all"]):
        status(program, world)
        return
    is_change = arguments[4:8] in (["--method", "POST", "--input", "-"], ["--method", "PUT", "--input", "-"])
    if arguments[:2] != ["api", "--hostname"] or (not is_change and any(each in arguments for each in ("-X", "--method", "--input", "-F"))):
        fail(f"{program}: this call is not known here: {arguments}")
    server = world["servers"].get(host)
    if not server or server["program"] != program:
        fail(f"{program}: not logged in to {host}")
    if os.name != "nt":
        time.sleep(0.3)  # this program is over so soon on Linux that no frame of the window sees it at work
    trouble = server.get("trouble")
    if isinstance(trouble, (int, float)):
        time.sleep(trouble)
    elif trouble == "offline":
        fail(f"error connecting to {host}\ncheck your internet connection")
    elif trouble == "garbage":
        print("<html><body>502 Bad Gateway</body></html>")
        return
    elif trouble == "shape":
        print(json.dumps({"data": {"r0": {"pullRequests": {"nodes": [None, 7, {"number": "x", "title": ["a"]}, {"number": 3}]}, "mergeRequests": {"nodes": [None, {"iid": 5, "author": 1}]}}}}))
        return
    if is_change:
        if not change(program, host, world, arguments[5], arguments[3]):
            send(program, host, world, arguments[3], json.loads(sys.stdin.buffer.read()))
    elif arguments[3] == "graphql":
        graphql(program, host, server, world, value_of(arguments, "-f").removeprefix("query="))
    else:
        rest(program, host, server, world, arguments[3])


sys.stdout.reconfigure(encoding="utf-8", newline="\n")
sys.stderr.reconfigure(encoding="utf-8")
main()
