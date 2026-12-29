"""Stands for gh and glab in the tests, so that no test talks to a server. The editor calls it as

    python -X utf8 fake_forge.py gh|glab <arguments>

The variable FAKE_FORGE names a folder with worlds.json, a list of worlds. The first question about the open requests of a
server is answered from the first world, the next one from the second, and so on; the last world stays. A world has

    servers   by host: program (gh or glab), login (True, or why it fails), repositories, and trouble: "offline", "garbage",
              "shape" (valid JSON of another form), or the seconds that each answer about requests takes
    pulls     repository (host/path), number, title, author, branch, target, commit, updated, draft, checks, merge, body, diff

Each call is a line of calls.jsonl. What only a server that changes something would do is refused.
"""
import json
import os
from pathlib import Path
import re
import sys
import time
from urllib.parse import unquote

FOLDER = Path(os.environ["FAKE_FORGE"])
CALLS = FOLDER / "calls.jsonl"
COST_OF_PROJECT, MOST_COST = 28, 250  # what a project with 50 merge requests costs at gitlab.com, and what it allows
REST_PAGE = 100


def fail(text, code=1):
    print(text, file=sys.stderr)
    sys.exit(code)


def calls():
    return [json.loads(line) for line in CALLS.read_text(encoding="utf-8").splitlines()] if CALLS.exists() else []


def is_list(call):
    return any(each.startswith("query=") and ("pullRequests(" in each or "mergeRequests(" in each) for each in call)


def value_of(arguments, name):
    return arguments[arguments.index(name) + 1] if name in arguments else ""


def world_of(host):
    worlds = json.loads((FOLDER / "worlds.json").read_text(encoding="utf-8"))
    asked = sum(is_list(call) and value_of(call, "--hostname") == host for call in calls())  # this one is there already
    return worlds[min(max(asked - 1, 0), len(worlds) - 1)] if host else worlds[0]


def github(pull, question):
    node = {"number": pull["number"], "title": pull["title"], "url": f"https://{pull['repository']}/pull/{pull['number']}", "isDraft": pull.get("draft", False),
            "author": {"login": pull["author"]}, "headRefName": pull["branch"], "baseRefName": pull["target"], "headRefOid": pull["commit"], "updatedAt": pull["updated"],
            "mergeStateStatus": pull.get("merge", "CLEAN"),
            "commits": {"nodes": [{"commit": {"statusCheckRollup": {"state": pull["checks"]} if pull.get("checks") else None}}]}, "body": pull.get("body", "")}
    return {name: value for name, value in node.items() if re.search(rf"\b{name}\b", question)}


def gitlab(pull, question):
    node = {"iid": str(pull["number"]), "title": pull["title"], "webUrl": f"https://{pull['repository']}/-/merge_requests/{pull['number']}", "draft": pull.get("draft", False),
            "author": {"username": pull["author"]}, "sourceBranch": pull["branch"], "targetBranch": pull["target"], "diffHeadSha": pull["commit"], "updatedAt": pull["updated"],
            "detailedMergeStatus": pull.get("merge", "MERGEABLE"), "headPipeline": {"status": pull["checks"]} if pull.get("checks") else None, "description": pull.get("body", "")}
    return {name: value for name, value in node.items() if re.search(rf"\b{name}\b", question)}


def graphql(program, host, server, world, question):
    is_gitlab = program == "glab"
    form = r'(r\d+):project\(fullPath:"([^"]+)"\)' if is_gitlab else r'(r\d+):repository\(owner:"([^"]+)",name:"([^"]+)"\)'
    asked = [(each[1], "/".join(each.groups()[1:])) for each in re.finditer(form, question)]
    if not asked or question.count("{") != question.count("}"):
        fail(f"{program}: the question was not understood: {question}")
    if is_gitlab and len(asked) * COST_OF_PROJECT > MOST_COST and is_list(["query=" + question]):
        print(json.dumps({"errors": [{"message": "Query has complexity of more than 250, which exceeds max complexity of 250"}]}))
        fail("glab: Query exceeds max complexity of 250")
    data, errors = {}, []
    if "rateLimit" in question:
        data["rateLimit"] = {"limit": 5000, "remaining": server.get("remaining", 4990), "resetAt": server.get("reset", "2030-01-01T00:00:00Z")}
    node, one, many = (gitlab, "mergeRequest", "mergeRequests") if is_gitlab else (github, "pullRequest", "pullRequests")
    for name, path in asked:
        if path not in server["repositories"]:
            data[name] = None
            errors.append({"type": "NOT_FOUND", "message": f"Could not resolve to a Repository with the name '{path}'."})
            continue
        pulls = [each for each in world["pulls"] if each["repository"] == f"{host}/{path}"]
        if number := re.search(rf'\b{one}\((?:number:|iid:")(\d+)', question):
            data[name] = {one: next((node(each, question) for each in pulls if each["number"] == int(number[1])), None)}
        else:
            ready = [each for each in pulls if not (is_gitlab and each.get("draft"))]  # GitHub cannot leave the drafts out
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
    found = re.fullmatch(r"projects/([^/]+)/merge_requests/(\d+)/raw_diffs" if program == "glab" else r"repos/(.+)/pulls/(\d+)", address)
    pull = found and next((each for each in world["pulls"] if each["repository"] == f"{host}/{unquote(found[1])}" and each["number"] == int(found[2])), None)
    if not pull:
        fail(f"{program}: Not Found (HTTP 404)")
    sys.stdout.write(pull.get("diff", ""))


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
    with CALLS.open("a", encoding="utf-8") as file:
        file.write(json.dumps([program, *arguments]) + "\n")
    host = value_of(arguments, "--hostname")
    world = world_of(host)
    if arguments in (["auth", "status", "--json", "hosts"], ["auth", "status", "--all"]):
        status(program, world)
        return
    if arguments[:2] != ["api", "--hostname"] or any(each in arguments for each in ("-X", "--method", "--input", "-F")):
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
    if arguments[3] == "graphql":
        graphql(program, host, server, world, value_of(arguments, "-f").removeprefix("query="))
    else:
        rest(program, host, server, world, arguments[3])


sys.stdout.reconfigure(encoding="utf-8", newline="\n")
sys.stderr.reconfigure(encoding="utf-8")
main()
