# MCP servers of a conversation

The page *MCP servers* (`/mcp`, or the menu of a conversation) lists the servers that Claude Code has for this conversation, with the
state of each. There a person turns one off or on, connects it again, adds one and removes one. Code: `src/agent/servers_page.*`.

## Who writes
Claude Code does, with `claude mcp add-json` and `claude mcp remove`, in the folder of the project and for the account of the
conversation. The editor writes none of its files. A server is for the person in this project (`local`), for everyone in it
(`project`, the file `.mcp.json`), or for all projects of the person (`user`). Only servers of these three can be removed here.

## Keys
- The values of variables and headers can be keys. The whole server goes to the program through its input (`add-json NAME -`), because
  other programs can read a command line. `claude mcp add` with `-e` or `-H` would show them there, so it is not used.
- They are typed in hidden fields. A crash report clears them, the form is wiped when it is sent or left, and they are taken out of an
  error of Claude Code. No log and no state of a check has them.
- Claude Code keeps them as plain text in its own file. For `.mcp.json`, which other people get, the page asks for `${NAME}` instead.
- A server is a program that starts by itself, so only the person adds or removes one: the buttons are off while an agent uses the
  window, and no agent uses or photographs the window while the form is open.

## When a change counts
A process of Claude Code does not learn of a server that was added after its start (tried with 2.1.337: `mcp_reconnect` answers "Server
not found"). A new conversation starts its process again by itself, which costs nothing. One with messages keeps its servers, and the
page offers to start it again and says the price: its next message is read with all that was said, without the price of the cache.
The list itself, and a server that still connects, cost no tokens.

## Checks
`tests/test_mcp_page.py`, with `tests/fake_mcp.py` in the place of `claude mcp`.
