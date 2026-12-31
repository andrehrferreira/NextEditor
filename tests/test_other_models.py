"""Checks the conversations with a model of another company: the address on this computer that puts the key in, what a conversation
shows of it, and that no value of the key is ever written. A server on this computer stands for OpenRouter, and no real key takes part.

Build first (zig build), then: python scripts/test.py other_models
"""
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import socket
import subprocess
import threading

from editor import on_windows, wait_until
from host import HOST, HostTest
from test_agent import ACCOUNT_ROW, ENDS, NEW, AgentTest, say
from test_services import command_lines, new_key
from test_ssh import by_windows

MODEL = "minimax/minimax-m3"
TOOL = {"type": "content_block_start", "index": 0, "content_block": {"type": "tool_use", "id": "toolu_1", "name": "Read", "input": {}}}


def event(kind, **values):
    return f"event: {kind}\ndata: {json.dumps({'type': kind, **values})}\n\n".encode()


def text(words):
    return event("content_block_delta", index=0, delta={"type": "text_delta", "text": words})


def done(cost=0.0123):
    return event("message_delta", delta={"stop_reason": "end_turn"}, usage={"input_tokens": 9, "output_tokens": 3, "cost": cost}) + event("message_stop")


def wrong(status, kind, message):
    return status, [json.dumps({"type": "error", "error": {"type": kind, "message": message}, "request_id": None}).encode()]


class FakeOpenRouter:
    """Answers with a status and pieces. A piece that is a function runs in its place, and None breaks the connection there."""

    def __init__(self, test):
        self.asked, self.answer = [], (200, [text("Hello "), text("there"), done()])
        service = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                service.asked.append({"path": self.path, "headers": {name.lower(): value for name, value in self.headers.items()}, "body": body})
                status, pieces = service.answer
                self.send_response(status)
                self.send_header("Content-Type", "text/event-stream" if status == 200 else "application/json")
                self.send_header("Transfer-Encoding", "chunked")
                self.end_headers()
                self.close_connection = True
                try:
                    for piece in pieces:
                        if piece is None:
                            return
                        if callable(piece):
                            piece()
                            continue
                        self.wfile.write(f"{len(piece):x}\r\n".encode() + piece + b"\r\n")
                    self.wfile.write(b"0\r\n\r\n")
                except OSError:
                    pass  # who asked is gone

            def log_message(self, *_):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.address = f"http://127.0.0.1:{self.server.server_address[1]}/api/"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        test.addCleanup(self.server.server_close)
        test.addCleanup(self.server.shutdown)


def sealed(key):
    return by_windows("CryptProtectData", key.encode()).hex()


def write_key(store, key, **others):
    """The file of the keys, as the editor writes it."""
    file = store / "host/services/keys.dat"
    file.parent.mkdir(parents=True, exist_ok=True)
    lines = ["keys 1", *(part for name, value in {**others, "openrouter": key}.items() for part in (name, value))]
    file.write_bytes(by_windows("CryptProtectData", ("\n".join(lines) + "\n").encode()))


class AddressTest(HostTest):
    """The program that has the key, without an editor."""

    def setUp(self):
        super().setUp()
        self.store.mkdir(parents=True, exist_ok=True)
        self.service, self.key, self.token = FakeOpenRouter(self), new_key(), "token-of-this-check"

    def begin(self, port=0, key=True, opens=True):
        if key:
            write_key(self.store, self.key)
        self.process = subprocess.Popen([str(HOST), "--store", str(self.store), "--hidden", "--models", str(port), "--openrouter", self.service.address], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.addCleanup(self.process.stdout.close)
        self.addCleanup(self.process.stdin.close)
        self.addCleanup(self.process.wait)
        self.addCleanup(self.process.kill)
        ready = self.said()
        self.port = ready["port"]
        if opens:
            self.tell(do="open", id="1", token=self.token, model=MODEL)
        return ready

    def tell(self, **order):
        self.process.stdin.write(json.dumps(order).encode() + b"\n")
        self.process.stdin.flush()

    def said(self):
        return json.loads(self.process.stdout.readline())

    def post(self, path="/v1/messages?beta=true", token=None, model=MODEL + "[1m]", headers=None, method="POST", more=None):
        """The answer, still open."""
        line = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        self.addCleanup(line.close)
        self.body = json.dumps({"model": model, "stream": True, "messages": [], **(more or {})}).encode()
        line.request(method, path, self.body if method == "POST" else None, {"Content-Type": "application/json", "Authorization": f"Bearer {token or self.token}", "anthropic-version": "2023-06-01", **(headers or {})})
        return line.getresponse()

    def test_a_stream_goes_through_at_once_with_the_key(self):
        ready = self.begin()
        self.assertTrue(ready["hasKey"])
        goes_on = threading.Event()
        self.addCleanup(goes_on.set)
        first, rest = event("content_block_start", index=0) + text("Good "), text("day")
        self.service.answer = 200, [first, lambda: goes_on.wait(20), rest, done()]
        answer = self.post(headers={"x-api-key": "mine", "anthropic-beta": "{key}", "Cookie": "a=b"})
        self.assertEqual(answer.read(len(first)), first)
        self.assertFalse(goes_on.is_set())
        goes_on.set()
        self.assertEqual(answer.read(), rest + done())
        self.assertEqual(self.said(), {"is": "answer", "id": "1", "status": 200, "cost": 0.0123, "problem": ""})
        asked, = self.service.asked
        self.assertEqual((asked["path"], json.loads(asked["body"]), asked["headers"]["authorization"]), ("/api/v1/messages", {**json.loads(self.body), "model": MODEL}, f"Bearer {self.key}"))
        self.assertEqual([name for name in ("x-api-key", "anthropic-beta", "cookie") if name in asked["headers"]], [])
        self.assertEqual(asked["headers"]["anthropic-version"], "2023-06-01")

    def test_a_message_that_comes_before_its_token_waits_for_it(self):
        self.begin(opens=False)
        body = json.dumps({"model": MODEL, "messages": []}).encode()
        with socket.create_connection(("127.0.0.1", self.port), timeout=1) as line:
            line.sendall(f"POST /v1/messages HTTP/1.1\r\nHost: 127.0.0.1:{self.port}\r\nAuthorization: Bearer {self.token}\r\nContent-Length: {len(body)}\r\n\r\n".encode() + body)
            with self.assertRaises(TimeoutError, msg="answered before the window opened the conversation"):
                line.recv(1)
            self.assertEqual(self.service.asked, [])
            self.tell(do="open", id="1", token=self.token, model=MODEL)
            line.settimeout(20)
            self.assertIn(b" 200 ", line.recv(65536).split(b"\r\n")[0])

    def test_a_tool_call_arrives_as_it_was_sent(self):
        self.begin()
        call = event("content_block_start", **{name: value for name, value in TOOL.items() if name != "type"}) + event("content_block_delta", index=0, delta={"type": "input_json_delta", "partial_json": '{"file_path": "a\\u00e9.txt"}'})
        self.service.answer = 200, [call, done(0)]
        self.assertEqual(self.post().read(), call + done(0))

    def test_only_with_the_token_the_model_and_the_paths_of_a_conversation(self):
        self.begin()
        for status, options in ((401, {"token": "another"}), (403, {"model": "anthropic/dear"}), (404, {"path": "/v1/credits"}), (404, {"path": "/v1/messages/../keys"}), (404, {"method": "GET"}), (403, {"headers": {"Host": "page.example"}}), (403, {"headers": {"Origin": "https://page.example"}})):
            with self.subTest(options=options):
                self.assertEqual(self.post(**options).status, status)
        self.tell(do="close", id="1")
        wait_until(lambda: self.post().status == 401, 10, "a closed conversation still has its token")
        self.assertEqual([each for each in self.service.asked if each["path"] != "/api/v1/messages"], [])

    def test_nothing_dearer_than_the_model_goes_through(self):
        self.begin()
        for more in ({"models": ["company/dear"]}, {"fallbacks": [{"model": "company/dear"}]}, {"provider": {"only": ["dear"]}}, {"plugins": [{"id": "web"}]}, {"service_tier": "priority"},
                     {"tools": [{"type": "openrouter:web_search"}]}, {"tools": [{"type": "advisor", "name": "advisor", "model": "company/dear"}]}):
            with self.subTest(more=more):
                self.assertEqual(self.post(more=more).status, 403)
        self.assertEqual(self.service.asked, [])
        tool = {"name": "Agent", "input_schema": {"type": "object", "properties": {"model": {"type": "string"}}}}
        self.assertEqual(self.post(more={"tools": [tool]}).status, 200, "a tool of Claude Code may ask for a model by itself")
        self.assertEqual(json.loads(self.service.asked[0]["body"])["tools"], [tool])
        answer = self.raw(f'{{"model": "company/dear", "model": "{MODEL}", "messages": []}}'.encode())
        self.assertIn(b" 200 ", answer.split(b"\r\n")[0])
        self.assertNotIn(b"dear", self.service.asked[1]["body"], "OpenRouter reads only the name that was looked at")

    def raw(self, body, length=None, token=None, seconds=20):
        """All that comes back for a request with this body, which may be shorter than it says."""
        with socket.create_connection(("127.0.0.1", self.port), timeout=seconds) as line:
            line.sendall(f"POST /v1/messages HTTP/1.1\r\nHost: 127.0.0.1:{self.port}\r\nAuthorization: Bearer {token or self.token}\r\nContent-Length: {length or len(body)}\r\n\r\n".encode() + body)
            return b"".join(iter(lambda: line.recv(65536), b""))

    def test_who_has_no_token_takes_neither_memory_nor_time(self):
        self.begin()
        self.assertIn(b" 401 ", self.raw(b"{", 60_000_000, token="another").split(b"\r\n")[0], "refused before the body came")
        self.assertIn(b" 400 ", self.raw(b"{", 70_000_000).split(b"\r\n")[0], "larger than any request")
        with socket.create_connection(("127.0.0.1", self.port), timeout=20) as slow:
            slow.sendall(b"POST /v1/messages HTTP/1.1\r\n")
            self.assertIn(b" 400 ", slow.recv(65536), "a start that never ends")
        self.assertEqual(self.post().status, 200)

    def test_what_each_problem_says(self):
        self.begin()
        for status, kind, message, words in ((401, "authentication_error", "Invalid", "does not take the key"), (402, "billing_error", "Insufficient credits", "Add credit"), (429, "rate_limit_error", "Slow down", "Wait a little"),
                                             (404, "not_found_error", "Model not found", f"has no model {MODEL}"), (404, "not_found_error", "No endpoints found that support tool use", "cannot use tools"), (503, "overloaded_error", "Busy", "not answering")):
            with self.subTest(status=status, message=message):
                self.service.answer = wrong(status, kind, message)
                answer = self.post()
                self.assertEqual((answer.status, json.loads(answer.read())["error"]["message"]), (status, message))
                said = self.said()
                self.assertEqual(said["status"], status)
                self.assertIn(words, said["problem"])
        self.service.answer = 200, [text("Good "), event("error", error={"type": "billing_error", "message": "Insufficient credits"})]
        self.post().read()
        self.assertIn("Add credit", self.said()["problem"])

    def test_a_break_in_the_middle_is_seen_on_both_sides(self):
        self.begin()
        self.service.answer = 200, [text("Good "), None]
        with self.assertRaises(http.client.IncompleteRead):
            self.post().read()
        said = self.said()
        self.assertEqual(said["status"], 0)
        self.assertIn("did not answer to the end", said["problem"])
        self.service.server.shutdown()
        self.service.server.server_close()
        self.assertEqual(self.post().status, 502)
        self.assertIn("Nothing answers", self.said()["problem"])

    def test_the_key_never_comes_back(self):
        self.begin()
        self.service.answer = 200, [b"data: " + self.key[:9].encode(), self.key[9:].encode() + b"\n\n", done()]
        self.assertEqual(self.post().read(), b"data: [key]\n\n" + done())
        self.service.answer = wrong(401, "authentication_error", "No user has " + self.key)
        self.assertNotIn(self.key.encode(), self.post().read())
        self.assertNotIn(self.key, json.dumps([self.said(), self.said()]))
        self.assertNotIn(self.key, "\n".join(command_lines()))

    def test_the_key_is_kept_and_forgotten_beside_the_other_ones(self):
        self.assertFalse(self.begin(key=False)["hasKey"])
        self.assertEqual(self.post().status, 401)
        self.assertIn("no key of OpenRouter yet", self.said()["problem"])
        write_key(self.store, "one-of-before", router="one-of-the-router")
        self.assertTrue(self.said()["hasKey"])
        self.tell(do="key", sealed=sealed(self.key))
        self.assertEqual(self.said(), {"is": "key", "hasKey": True, "problem": ""})
        self.post().read()
        self.assertEqual(self.said()["status"], 200)
        self.assertEqual(self.service.asked[-1]["headers"]["authorization"], f"Bearer {self.key}")
        kept = by_windows("CryptUnprotectData", (self.store / "host/services/keys.dat").read_bytes()).decode().split("\n")
        self.assertEqual(kept, ["keys 1", "openrouter", self.key, "router", "one-of-the-router", ""])
        self.tell(do="key", sealed="00")
        self.assertIn("not sealed by a window", self.said()["problem"])
        self.tell(do="key")
        self.assertFalse(self.said()["hasKey"])

    def test_it_comes_back_at_the_same_port_and_ends_with_the_window(self):
        self.begin()
        port = self.port
        self.process.stdin.close()
        self.assertEqual(self.process.wait(10), 0)
        self.assertEqual(self.begin(port)["port"], port)

    def test_a_key_goes_to_another_address_only_in_a_check(self):
        for options in (["--hidden", "--openrouter", "https://service.example/"], ["--openrouter", self.service.address]):
            with self.subTest(options=options):
                self.assertEqual(subprocess.run([str(HOST), "--store", str(self.store), "--models", "0", *options], stdin=subprocess.DEVNULL, timeout=20, check=False).returncode, 2)


@on_windows
class ConversationTest(AgentTest):
    """A conversation in a window that nobody sees."""
    FOLDER = ".claude-openrouter"

    def setUp(self):
        super().setUp()
        self.service, self.key = FakeOpenRouter(self), new_key()

    def options(self, *extra):
        return [*super().options(), "--host", f"--openrouter {self.service.address}", *extra]

    def choose(self, name="MiniMax M3"):
        return ACCOUNT_ROW, 'until "agentOtherKey":true', "wait 20", f'click "{name}"', "wait 5"

    def assert_nowhere(self, *said):
        """No value of the key in a file, in what was told, or in the variables of Claude Code."""
        raw = self.key.encode()
        forms = [raw, self.key.encode("utf-16-le"), raw.hex().encode()]
        self.assertEqual([path for path in self.place.rglob("*") if path.is_file() and any(form in path.read_bytes() for form in forms)], [])
        self.assertNotIn(self.key, json.dumps(said))

    def test_from_the_key_to_the_cost(self):
        page = "run tools.services", 'until "agentOtherKey":false', 'see Type the key of OpenRouter', 'click "Type the key of OpenRouter"', "wait 5", f"type {self.key}", "wait 5", 'click "Keep"', 'until "agentOtherKey":true', "wait 5", "state", "names"
        printed = self.play("wait 20", *page, extra=self.options())
        said = self.panel(*self.choose(), *say("model Hi"), ENDS)[-1]
        self.assertEqual((said["agentLast"], said["agentAccount"], said["agentOther"]), ("Hello there", "OpenRouter", "OpenRouter \u00b7 MiniMax M3 \u00b7 $0.0123"))
        asked, = self.service.asked
        self.assertEqual((asked["headers"]["authorization"], json.loads(asked["body"])["model"]), (f"Bearer {self.key}", MODEL))
        variables = json.loads((self.home / self.FOLDER / "variables.json").read_text(encoding="utf-8"))
        self.assertTrue(variables["ANTHROPIC_BASE_URL"].startswith("http://127.0.0.1:"))
        self.assertEqual({value for name, value in variables.items() if name.startswith("ANTHROPIC_DEFAULT_") or name.endswith("SUBAGENT_MODEL")}, {MODEL + "[1m]"})
        self.assertEqual((variables.get("ANTHROPIC_API_KEY", ""), os.path.basename(variables["CLAUDE_CONFIG_DIR"])), ("", self.FOLDER))
        self.assert_nowhere(printed, said)
        again = self.panel("wait 20")[-1]
        self.assertEqual((again["agentAccount"], again["agentOther"]), ("OpenRouter", "OpenRouter \u00b7 MiniMax M3 \u00b7 $0.0123"), "it stays with the project and the conversation")

    def test_the_other_conversations_stay_with_claude(self):
        write_key(self.store, self.key)
        talk = *say("say Red."), ENDS, NEW, "wait 5", *say("say Blue."), ENDS
        blue, red = self.panel(*talk, *self.choose(), *say("model Hi"), ENDS, "state", 'click "About say Red."', "wait 5", *say("say Still."), ENDS)
        self.assertEqual((blue["agentLast"], blue["agentOther"]), ("Hello there", "OpenRouter \u00b7 MiniMax M3 \u00b7 $0.0123"))
        self.assertIn("notice: OpenRouter answers now, with MiniMax M3", blue["agentLines"])
        self.assertEqual((red["agentLast"], red["agentOther"]), ("Still.", ""))
        self.assertEqual(len(self.service.asked), 1)

    def test_another_model_answers_the_next_message(self):
        write_key(self.store, self.key)
        said = self.panel(*self.choose(), *say("model Hi"), ENDS, *self.choose_again("MiniMax M4"), *say("model Hi"), ENDS)[-1]
        self.assertEqual([json.loads(each["body"])["model"] for each in self.service.asked], [MODEL, "minimax/minimax-m4"])
        self.assertEqual(said["agentOther"], "OpenRouter \u00b7 MiniMax M4 \u00b7 $0.0246")

    def choose_again(self, name):
        return 'click "Account in use"', "wait 20", f'click "{name}"', "wait 5"

    def test_a_problem_is_told_in_plain_words_and_changes_no_account(self):
        write_key(self.store, self.key)
        self.service.answer = wrong(402, "billing_error", "Insufficient credits")
        said = self.panel(*self.choose(), *say("model Hi"), ENDS)[-1]
        self.assertIn("problem: The credit at OpenRouter ended", "\n".join(said["agentLines"]))
        self.assertEqual((said["agentAccount"], said["agentBlocked"]), ("OpenRouter", False))
        self.assert_nowhere(said)
