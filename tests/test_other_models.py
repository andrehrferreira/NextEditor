"""Checks the conversations with a model of another company: the address on this computer that puts the key in, what a conversation
shows of it, and that no value of the key is ever written. A server on this computer stands for OpenRouter, and another one for the
router of the person. No real key takes part, and the real router is never asked.

Build first (zig build), then: python scripts/test.py other_models
"""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import socket
import subprocess
import threading

from editor import on_windows, wait_until
from fake_services import FakeService, chat, error, meshy
from host import HOST, HostTest
from test_agent import ACCOUNT_ROW, ENDS, NEW, AgentTest, say
from test_services import ServicesTest, command_lines, new_key
from test_ssh import by_windows

MODEL = "minimax/minimax-m3"
GROK, KIMI = "xai/grok-4.7", "kimi/kimi-for-coding"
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

    path = "api/"

    def __init__(self, test):
        self.asked, self.answer = [], (200, [text("Hello "), text("there"), done()])
        self.looked, self.models, self.headers = [], [], {}
        service = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_GET(self):
                self.close_connection = True  # or a server that was stopped would still answer on it
                service.looked.append((self.path, self.headers.get("Authorization")))
                body = json.dumps({"object": "list", "data": service.models}).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                service.asked.append({"path": self.path, "headers": {name.lower(): value for name, value in self.headers.items()}, "body": body})
                status, pieces = service.answer
                self.send_response(status)
                self.send_header("Content-Type", "text/event-stream" if status == 200 else "application/json")
                self.send_header("Transfer-Encoding", "chunked")
                for name, value in service.headers.items():
                    self.send_header(name, value)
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
        self.address = f"http://127.0.0.1:{self.server.server_address[1]}/{self.path}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        test.addCleanup(self.server.server_close)
        test.addCleanup(self.server.shutdown)

    def stop(self):
        self.server.shutdown()
        self.server.server_close()


class FakeRouter(FakeOpenRouter):
    """Stands for the router of the person, with the names and sizes that the real one tells."""
    path = ""

    def __init__(self, test):
        super().__init__(test)
        sizes = {"cc/claude-opus-5-6": 1000000, "xai/grok-4.6": 500000, GROK: 500000, "xai/grok-code-fast-1": 256000, "xai/grok-3": 131072, "kimi/k3.1-pro": 1048576, "kimi/k3": 1048576, KIMI: 262144}
        self.models = [{"id": id, "object": "model", "context_length": size, "capabilities": {"tools": True}} for id, size in sizes.items()]
        self.models.append({"id": "xai/grok-9-picture", "context_length": 500000, "capabilities": {"tools": False, "imageOutput": True}})


def sealed(key):
    return by_windows("CryptProtectData", key.encode()).hex()


def write_key(store, key, **others):
    """The file of the keys, as the editor writes it."""
    file = store / "host/services/keys.dat"
    file.parent.mkdir(parents=True, exist_ok=True)
    lines = ["keys 1", *(part for name, value in {**others, "openrouter": key}.items() for part in (name, value))]
    file.write_bytes(by_windows("CryptProtectData", ("\n".join(lines) + "\n").encode()))


@contextmanager
def held(file):
    """The file while another program, such as a backup, lets nobody else open it."""
    system = ctypes.WinDLL("kernel32", use_last_error=True)
    system.CreateFileW.argtypes = wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE
    system.CreateFileW.restype, system.CloseHandle.argtypes = wintypes.HANDLE, (wintypes.HANDLE,)
    handle = system.CreateFileW(str(file), 0x80000000, 0, None, 3, 0, None)  # to read, shared with nobody, only one that exists
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        yield
    finally:
        system.CloseHandle(handle)


class AddressLine(HostTest):
    """The program that has the key, without an editor."""

    def setUp(self):
        super().setUp()
        self.store.mkdir(parents=True, exist_ok=True)
        self.service, self.key, self.token = FakeOpenRouter(self), new_key(), "token-of-this-check"

    def begin(self, port=0, key=True, opens=True, options=()):
        if key:
            write_key(self.store, self.key)
        self.process = subprocess.Popen([str(HOST), "--store", str(self.store), "--hidden", "--models", str(port), "--openrouter", self.service.address, *options], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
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


class AddressTest(AddressLine):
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
        self.assertEqual([(said["service"], said["hasKey"]) for said in (self.said(), self.said())], [("openrouter", True), ("router", True)])
        self.tell(do="key", sealed=sealed(self.key))
        self.assertEqual(self.said(), {"is": "key", "service": "openrouter", "hasKey": True, "problem": ""})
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
class RouterAddressTest(AddressLine):
    """The same program, on its way to the router of the person."""

    def setUp(self):
        super().setUp()
        self.router, self.router_key = FakeRouter(self), new_key()

    def begin_router(self, model=GROK, key=True):
        if key:
            write_key(self.store, self.key, router=self.router_key)
        ready = self.begin(key=False, opens=False, options=("--router", self.router.address))
        self.tell(do="open", id="1", token=self.token, service="router", model=model)
        return ready, self.said()

    def test_the_list_has_grok_and_kimi_with_their_sizes_and_nothing_of_claude(self):
        ready, said = self.begin_router()
        self.assertEqual((ready["hasRouterKey"], ready["looks"]), (True, True))
        self.assertEqual((said["is"], said["isThere"]), ("router", True))
        self.assertEqual({each["id"]: each["size"] for each in said["models"] if each["isOffered"]}, {GROK: 500000, "xai/grok-code-fast-1": 256000, "kimi/k3.1-pro": 1048576, KIMI: 262144})
        self.assertEqual({each["id"] for each in said["models"] if not each["isOffered"]}, {"xai/grok-4.6", "xai/grok-3", "kimi/k3"}, "no account of Claude, and none without tools")
        for _ in range(5):
            self.tell(do="look")
        self.tell(do="key", service="openrouter")
        self.assertEqual(self.said()["is"], "key")
        self.assertEqual(self.router.looked, [("/v1/models", None)], "asked once a minute, and without the key")

    def test_a_stream_with_tools_goes_through_with_the_key_of_the_router(self):
        self.begin_router()
        call = event("content_block_start", **{name: value for name, value in TOOL.items() if name != "type"}) + event("content_block_delta", index=0, delta={"type": "input_json_delta", "partial_json": '{"file_path": "a.txt"}'})
        goes_on = threading.Event()
        self.addCleanup(goes_on.set)
        self.router.answer = 200, [call, lambda: goes_on.wait(20), done()]
        tool = {"name": "Read", "input_schema": {"type": "object"}}
        answer = self.post(model=GROK + "[1m]", more={"tools": [tool]})
        self.assertEqual(answer.read(len(call)), call)
        goes_on.set()
        self.assertEqual(answer.read(), done())
        self.assertEqual(self.said(), {"is": "answer", "id": "1", "status": 200, "cost": 0, "problem": ""}, "a plan has no price for one answer")
        asked, = self.router.asked
        self.assertEqual((asked["path"], asked["headers"]["authorization"]), ("/v1/messages", f"Bearer {self.router_key}"))
        self.assertEqual((json.loads(asked["body"])["model"], json.loads(asked["body"])["tools"]), (GROK, [tool]))
        self.assertEqual(self.service.asked, [], "OpenRouter has nothing to do with it")

    def test_no_account_of_claude_goes_through_the_router(self):
        self.begin_router(model="cc/claude-opus-5-6")
        self.assertEqual(self.post(model="cc/claude-opus-5-6").status, 403)
        self.assertEqual(self.router.asked, [])

    def test_a_problem_is_told_in_plain_words_and_is_not_asked_again(self):
        self.begin_router()
        for status, headers, message, words, is_last in ((429, {}, "usage limit reached", "is at its limit", True), (429, {"Retry-After": "3600"}, "usage limit reached", "is at its limit", True), (429, {"Retry-After": "5"}, "slow down", "is at its limit", False),
                                                         (401, {}, "Invalid API key", "does not take the key", True), (404, {}, "No credentials for provider: xai", "has no login for", True), (503, {}, "busy", "is not answering at your router", True)):
            with self.subTest(status=status, headers=headers, message=message):
                self.router.answer, self.router.headers = wrong(status, "api_error", message), headers
                answer = self.post(model=GROK)
                answer.read()
                self.assertEqual((answer.status, answer.headers.get("x-should-retry")), (status, "false" if is_last else None))
                said = self.said()["problem"]
                self.assertIn(words, said)
                self.assertNotRegex(said, "(?i)credit at|openrouter|[$]")
        self.assertEqual(len(self.router.asked), 6)

    def test_a_router_that_is_gone(self):
        self.begin_router()
        self.router.stop()
        answer = self.post(model=GROK)
        self.assertEqual((answer.status, answer.headers.get("x-should-retry")), (502, "false"))
        self.assertIn("Look if it runs", self.said()["problem"])

    def test_without_a_key_nothing_is_sent(self):
        ready, said = self.begin_router(key=False)
        self.assertEqual((ready["hasRouterKey"], said["isThere"]), (False, True))
        answer = self.post(model=GROK)
        self.assertEqual((answer.status, answer.headers.get("x-should-retry")), (401, "false"))
        self.assertIn("at Local router", self.said()["problem"])
        self.assertEqual(self.router.asked, [])
        self.tell(do="key", service="router", sealed=sealed(self.router_key))
        self.assertEqual(self.said(), {"is": "key", "service": "router", "hasKey": True, "problem": ""})
        self.assertEqual(self.post(model=GROK).status, 200)

    def test_a_check_without_a_stand_in_never_asks_the_router_of_the_person(self):
        write_key(self.store, self.key, router=self.router_key)
        self.assertFalse(self.begin(key=False, opens=False)["looks"])
        self.tell(do="look")
        self.tell(do="open", id="1", token=self.token, service="router", model=GROK)
        self.assertEqual(self.post(model=GROK).status, 502)
        self.assertEqual((self.said()["is"], self.said_soon()), ("answer", None), "it looked for a router")

    def said_soon(self, seconds=3):
        """What it says in this time, or None."""
        said = []
        reader = threading.Thread(target=lambda: said.append(self.said()), daemon=True)
        reader.start()
        reader.join(seconds)
        if said:
            return said[0]
        self.process.kill()  # ends the line that the thread reads
        reader.join(10)
        return None

    def test_another_address_of_the_router_is_only_for_a_check(self):
        for options in (["--hidden", "--router", "https://service.example/"], ["--router", self.router.address]):
            with self.subTest(options=options):
                self.assertEqual(subprocess.run([str(HOST), "--store", str(self.store), "--models", "0", *options], stdin=subprocess.DEVNULL, timeout=20, check=False).returncode, 2)


@on_windows
class SharedKeysTest(AddressLine, ServicesTest):
    """The file of the keys has two writers, the host and the address of a window. Both run here, each in its own process."""

    def open_host(self):
        self.fakes = {"openrouter": FakeService(self), "meshy": FakeService(self), "tripo": FakeService(self)}
        self.fakes["openrouter"].answers, self.fakes["meshy"].answers = [chat("Yes.")], [meshy(self.fakes["meshy"])]
        (self.services / "stand-ins.json").write_text(json.dumps({name: fake.address for name, fake in self.fakes.items()}), encoding="utf-8")
        self.agent, self.page = self.host(), self.line("window")
        self.page.call("services.list")

    def by_host(self, service, key=None):
        self.page.call("services.key", service=service, **({"sealed": sealed(key)} if key else {}))

    def by_window(self, key=None):
        self.tell(do="key", **({"sealed": sealed(key)} if key else {}))
        said = self.said()
        while said["is"] != "key":
            said = self.said()
        self.assertEqual((said["hasKey"], said["problem"]), (bool(key), ""))

    def host_has(self, service="openrouter"):
        return self.page.call("services.list")["services"][service]["hasKey"]

    def test_the_host_uses_the_key_that_a_window_wrote(self):
        self.open_host()
        self.says_yes()
        self.begin(key=False)
        first, second = new_key(), new_key()
        self.fakes["openrouter"].answers = [error(401, "no user")]
        self.by_window(first)
        wait_until(self.host_has, 10, "the page does not show the key of the window")
        self.refuses("", self.call, "ask_model", question="Why?")
        self.assertEqual(self.standing("openrouter", "chat")["state"], "key refused")
        self.fakes["openrouter"].answers = [chat("Yes.")]
        self.by_window(second)
        wait_until(lambda: self.standing("openrouter", "chat")["state"] == "ready", 10, "the host does not try the new key")
        self.call("ask_model", question="Why?")
        asked = [key for key in self.fakes["openrouter"].keys() if key]
        self.assertEqual((asked[0], asked[-1]), (f"Bearer {first}", f"Bearer {second}"))
        self.by_window()
        wait_until(lambda: not self.host_has(), 10, "the page shows a key that was forgotten")
        self.assert_never_written(self.page.call("services.list"), keys=(first, second))

    def test_neither_takes_away_what_the_other_wrote(self):
        self.open_host()
        self.begin(key=False)
        window, host, another = new_key(), new_key(), new_key()
        self.by_window(window)
        self.by_host("meshy", host)
        self.assert_kept({"openrouter": window, "meshy": host})
        self.by_window(another)
        self.by_host("meshy")
        self.assert_kept({"openrouter": another})
        self.by_window()
        self.by_host("tripo", host)
        self.assert_kept({"tripo": host})
        self.by_host("openrouter", window)
        wait_until(lambda: self.said()["hasKey"])
        self.post().read()
        self.assertEqual(self.service.asked[-1]["headers"]["authorization"], f"Bearer {window}")

    def test_both_write_at_once(self):
        self.open_host()
        self.begin(key=False)
        with ThreadPoolExecutor(2) as pool:
            for _ in range(25):
                keys = {"openrouter": new_key(), "meshy": new_key()}
                for written in [pool.submit(self.by_window, keys["openrouter"]), pool.submit(self.by_host, "meshy", keys["meshy"])]:
                    written.result(30)
                self.assert_kept(keys)
        self.says_yes()

        def uses_the_last():  # the host looks at the file once in a while, and had a key of an earlier round
            self.call("ask_model", question="Why?")
            return [key for key in self.fakes["openrouter"].keys() if key][-1] == f"Bearer {keys['openrouter']}"
        wait_until(uses_the_last, 10, "the host goes on with an older key")
        self.assertEqual([file.name for file in self.services.glob("keys*")], ["keys.dat"])

    def test_a_file_that_cannot_be_read_now_is_not_lost(self):
        write_key(self.store, self.key, meshy="one-of-meshy")
        file = self.services / "keys.dat"
        before = file.read_bytes()
        with held(file):
            self.open_host()
            self.assertFalse(self.begin(key=False)["hasKey"])
            self.refuses("cannot be read at this moment", self.by_host, "tripo", new_key())
            self.tell(do="key")
            self.assertIn("cannot be read at this moment", self.said()["problem"])
        self.assertEqual(file.read_bytes(), before)
        wait_until(self.host_has, 10, "the host does not look again")
        self.assertTrue(self.said()["hasKey"])
        self.by_host("tripo", another := new_key())
        self.assert_kept({"openrouter": self.key, "meshy": "one-of-meshy", "tripo": another})
        self.assertEqual([each.name for each in self.services.glob("keys*")], ["keys.dat"])

    def test_a_file_that_is_half_written_stays(self):
        write_key(self.store, self.key)
        file = self.services / "keys.dat"
        whole = file.read_bytes()
        file.write_bytes(whole[:len(whole) // 2])
        self.open_host()
        self.assertFalse(self.begin(key=False)["hasKey"])
        wait_until(lambda: "have to be typed again" in self.log())
        file.write_bytes(whole)
        wait_until(self.host_has, 10, "the host does not look again")
        self.assertTrue(self.said()["hasKey"])
        file.write_bytes(whole[:len(whole) // 2])  # while both have the key in memory, which goes on
        self.by_host("meshy", another := new_key())
        self.assert_kept({"openrouter": self.key, "meshy": another})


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

    def late(self, seconds, *steps, has_key=True):
        """A window that knows the model already, and whose address opens after so many seconds."""
        write_key(self.store, self.key)
        self.panel(*self.choose())
        if not has_key:
            (self.store / "host/services/keys.dat").unlink()
        return self.panel(*steps, extra=("--host", f"--openrouter {self.service.address} --late {seconds}"))

    def test_messages_wait_for_an_address_that_opens_late(self):
        waits, there = self.late(6, *say("say Red."), *say("say Blue."), "state", 'until "agentLast":"Blue."', ENDS)
        self.assertEqual((waits["agentWaitsForModel"], waits["agentQueue"], waits["agentAnswering"]), (True, 2, False))
        self.assertEqual([line for line in there["agentLines"] if line.startswith(("person", "text", "problem"))], ["person: say Red.", "person: say Blue.", "text: Red.", "text: Blue."])
        self.assertEqual((there["agentWaitsForModel"], there["agentQueue"], bool(there["agentTitle"])), (False, 0, True))

    def test_an_address_that_never_opens_is_told_and_the_message_stays(self):
        waits, told = self.late(60, *say("say Red."), "wait 5", "state", "later 31", "wait 5", 'see Try again')
        self.assertEqual((waits["agentWaitsForModel"], "problem" in "".join(waits["agentLines"])), (True, False))
        self.assertIn("problem: The way to the model did not open yet", "\n".join(told["agentLines"]))
        self.assertEqual((told["agentWaitsForModel"], told["agentAnswering"], told["agentQueue"]), (False, False, 0))
        self.assertEqual(self.panel("wait 5")[-1]["agentDraft"], "say Red.", "the next window has it too")

    def test_what_waits_can_be_taken_back(self):
        said = self.late(60, *say("say Red."), "wait 5", 'click "Edit queued message"', "wait 5")[-1]
        self.assertEqual((said["agentDraft"], said["agentQueue"], said["agentWaitsForModel"]), ("say Red.", 0, False))

    def test_a_missing_key_is_told_when_the_address_is_there(self):
        said = self.late(1, *say("say Red."), 'until "agentWaitsForModel":true', 'until "agentWaitsForModel":false', "wait 5", has_key=False)[-1]
        self.assertIn("problem: There is no key of OpenRouter yet", "\n".join(said["agentLines"]))


@on_windows
class RouterConversationTest(AgentTest):
    """A conversation with Grok or Kimi, by a server that stands for the router of the person."""
    FOLDER = ".claude-router"

    def setUp(self):
        super().setUp()
        self.router, self.key = FakeRouter(self), new_key()

    def options(self, *extra):
        return [*super().options(), "--host", f"--router {self.router.address}", *extra]

    def choose(self, name="Grok 4.7"):
        return ACCOUNT_ROW, 'until "agentRouter":"there"', "wait 20", f'click "{name}"', "wait 5"

    def test_from_the_key_to_the_answer(self):
        router = self.router
        self.router.answer = 200, [text("Hello "), text("there"), done(0.5)]
        key = ACCOUNT_ROW, 'until "agentRouter":"no key"', "wait 20", 'click "Type its key in the page AI Services"', "wait 5", f"type {self.key}", "wait 5", 'click "Keep"', 'until "agentRouter":"there"'
        said = self.panel(*key, "wait 5", *self.choose(), *say("model Hi"), ENDS)[-1]
        self.assertEqual((said["agentLast"], said["agentAccount"], said["agentOther"]), ("Hello there", "Your router", "Your router \u00b7 Grok 4.7"), "a plan has no price")
        asked, = router.asked
        self.assertEqual((asked["headers"]["authorization"], json.loads(asked["body"])["model"]), (f"Bearer {self.key}", GROK))
        variables = json.loads((self.home / self.FOLDER / "variables.json").read_text(encoding="utf-8"))
        self.assertEqual({value for name, value in variables.items() if name.startswith("ANTHROPIC_DEFAULT_") or name.endswith("SUBAGENT_MODEL")}, {GROK + "[1m]"})
        self.assertNotIn(self.key, json.dumps([variables, said]))
        self.assertEqual(self.panel("wait 20")[-1]["agentOther"], "Your router \u00b7 Grok 4.7", "it stays with the project and the conversation")

    def test_the_room_of_the_model_comes_from_the_list(self):
        write_key(self.store, "one-of-openrouter", router=self.key)
        grok, kimi = self.panel(*self.choose(), *say("context 250000 | settings"), ENDS, 'until "agentContext":50', "state", 'click "Account in use"', "wait 20", 'click "Kimi For Coding"', "wait 5", *say("settings"), ENDS)
        self.assertEqual([json.loads(each["agentLast"])["autoCompactWindow"] for each in (grok, kimi)], [500000, 262144])
        self.assertEqual(kimi["agentOther"], "Your router \u00b7 Kimi For Coding")
        less = self.panel('until "agentRouter":"there"', *say("settings"), ENDS, extra=("--set", "agent.compact-at=150"))[-1]
        self.assertEqual(json.loads(less["agentLast"])["autoCompactWindow"], 150000, "the person wants it earlier")

    def test_a_plan_at_its_limit_changes_no_account_and_asks_once(self):
        self.two_accounts()
        self.settle({**self.stored(), "automatic": True})
        write_key(self.store, "one-of-openrouter", router=self.key)
        self.router.answer = wrong(429, "rate_limit_error", "usage limit reached")
        said = self.panel(*self.choose(), *say("model Hi"), ENDS, "wait 60")[-1]
        self.assertIn(f"problem: The plan behind {GROK} is at its limit", "\n".join(said["agentLines"]))
        self.assertEqual((said["agentAutomatic"], said["agentAccount"], said["agentBlocked"], len(self.router.asked)), (True, "Your router", False, 1))

    def test_a_limit_of_claude_does_not_go_on_with_the_router(self):
        self.account(".claude", used=0.1, small=True)
        self.settle({"accounts": [{"name": "Main", "folder": self.path(".claude"), "on": True}], "account": self.path(".claude"), "automatic": True})
        write_key(self.store, "one-of-openrouter", router=self.key)
        said = self.panel(*self.choose(), *say("model Hi"), ENDS, NEW, "wait 5", ACCOUNT_ROW, "wait 20", 'click "Main"', "wait 5", *say("limit"), 'until "agentBlocked":true', "wait 60")[-1]
        self.assertEqual((said["agentAutomatic"], said["agentAccount"], said["agentOther"], said["agentBlocked"]), (True, "Main", "", True))
        self.assertEqual(len(self.router.asked), 1, "only what the person asked for there")

    def test_a_router_that_is_gone_says_so_and_is_not_asked_again(self):
        write_key(self.store, "one-of-openrouter", router=self.key)
        self.panel(*self.choose(), *say("model Hi"), ENDS)
        self.router.stop()
        said = self.panel('until "agentRouter":"gone"', *say("model Hi"), ENDS)[-1]
        self.assertIn("problem: Your router did not answer to the end", "\n".join(said["agentLines"]))
        self.assertEqual((said["agentAccount"], said["agentBlocked"]), ("Your router", False))
