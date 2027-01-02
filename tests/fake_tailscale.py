"""Stands for tailscale.exe in the tests, so nothing of the network of the person is touched. What it knows is in
tailscale.json beside the folder of the variable FAKE_TAILSCALE: {"state", "name", "login", "tags", "link", "serve"}.
Each call is a line of calls.jsonl there.
"""
import json
import os
from pathlib import Path
import sys

FOLDER = Path(os.environ["FAKE_TAILSCALE"])
FILE = FOLDER / "tailscale.json"


def main(arguments):
    with (FOLDER / "calls.jsonl").open("a", encoding="utf-8") as calls:
        calls.write(json.dumps(arguments) + "\n")
    known = json.loads(FILE.read_text(encoding="utf-8"))
    if arguments == ["status", "--json"]:
        self = {"DNSName": known["name"] + ".", "UserID": 12345, **({"Tags": known["tags"]} if known.get("tags") else {})}
        print(json.dumps({"BackendState": known["state"], "Self": self, "User": {"12345": {"ID": 12345, "LoginName": known["login"]}}}, indent=2))
    elif arguments == ["serve", "status", "--json"]:
        print(json.dumps(known.get("serve", {}), indent=2))
    elif arguments == ["up"]:
        known["state"] = "Running"
        FILE.write_text(json.dumps(known), encoding="utf-8")
    elif arguments[0] == "serve" and arguments[-1] == "off":
        known["serve"] = {}
        FILE.write_text(json.dumps(known), encoding="utf-8")
    elif arguments[:3] == ["serve", "--bg", "--yes"] and known.get("link"):
        print("\nServe is not enabled on your tailnet.\nTo enable, visit:\n\n         " + known["link"] + "\n")
        sys.stdout.flush()
        sys.stdin.read()
    elif arguments[:3] == ["serve", "--bg", "--yes"]:
        port = arguments[3].removeprefix("--https=")
        known["serve"] = {"TCP": {port: {"HTTPS": True}}, "Web": {f"{known['name']}:{port}": {"Handlers": {"/": {"Proxy": arguments[4]}}}}}
        FILE.write_text(json.dumps(known), encoding="utf-8")
        print(f"Available within your tailnet:\n\nhttps://{known['name']}:{port}/\n")
    else:
        sys.exit("fake_tailscale does not know " + " ".join(arguments))


main(sys.argv[1:])
