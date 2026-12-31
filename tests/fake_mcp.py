"""`claude mcp add-json` and `claude mcp remove` of fake_claude.py. The servers are in servers.json of the folder of the account, by
their scope, and mcp.jsonl has each command line as the other programs of the computer could read it."""
import json
import os
import sys


def servers_of(config):
    file = config / "servers.json"
    return json.loads(file.read_text(encoding="utf-8")) if file.is_file() else {}


def states_of(config):
    """What mcp_status says of them. A process knows only those that were there when it started."""
    return [{"name": name, "status": "connected", "scope": scope, "config": server} for scope, all_of in servers_of(config).items() for name, server in all_of.items()]


def change(config, arguments):
    """Returns the code that the program ends with."""
    with (config / "mcp.jsonl").open("a", encoding="utf-8") as file:
        file.write(json.dumps({"line": arguments, "folder": os.getcwd()}) + "\n")
    verb, _, scope, _, name = arguments[:5]
    servers = servers_of(config)
    if verb == "add-json":
        server = json.loads(sys.stdin.read() if arguments[5] == "-" else arguments[5])
        if name == "refused":
            print(f"Invalid configuration: {json.dumps(server)}")
            return 1
        servers.setdefault(scope, {})[name] = server
    elif servers.get(scope, {}).pop(name, None) is None:
        print(f'No MCP server named "{name}" in {scope} scope')
        return 1
    (config / "servers.json").write_text(json.dumps(servers), encoding="utf-8")
    print(f"{'Added stdio' if verb == 'add-json' else 'Removed'} MCP server {name}")
    return 0
