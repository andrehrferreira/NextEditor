"""Chrome for the tests of the browser: the installed one, without a window, with a profile of its own that is gone after them.

It is led through the two pipes of its debugger, which is also the only official way to load an unpacked extension into it
(Extensions.loadUnpacked). On Windows it finds a bridge only by the registry, which a test does not write. So the test starts the
real nextbrowser.exe itself, and stands between it and the extension: in the place of chrome.runtime.connectNative there is a
port that goes through the debugger. Everything else is as for a person.
"""
import base64
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import threading
import time

from editor import PROGRAM, ROOT, nexteditor, wait_until

EXTENSION = Path(os.environ.get("NEXTBROWSER_EXTENSION", ROOT / "extension"))  # the variable names another one
ORIGIN = "chrome-extension://jogacaaedmannddakooidjdlahimhblb/"
PLACES = [Path(os.environ.get(name, "C:/"), "Google/Chrome/Application/chrome.exe") for name in ("PROGRAMFILES", "PROGRAMFILES(X86)", "LOCALAPPDATA")]
CHROME = next((each for each in PLACES if each.is_file()), None)
PORT = """(() => {
    const ports = globalThis.testPorts ??= [];
    chrome.runtime.connectNative = () => {
        const heard = [], ended = [];
        const port = {onMessage: {addListener: f => heard.push(f)}, onDisconnect: {addListener: f => ended.push(f)}, postMessage: message => testSend(JSON.stringify(message)), heard, ended};
        ports.push(port);
        return port;
    };
})()"""


class Chrome:
    def __init__(self, profile):
        self.is_developing = False
        self.last, self.lock, self.arrived = 0, threading.Lock(), threading.Condition()
        self.profile, self.bridge, self.watched = profile, None, profile.parent / "watched"
        shutil.copytree(EXTENSION, self.watched)
        # Chrome asks a person before it opens a page without https, and the pages of the tests have none.
        # Its downloads stay in the folder of the test, not in the one of the person.
        (profile / "Default").mkdir(parents=True)
        (profile / "Default/Preferences").write_text(json.dumps({"download": {"default_directory": str(profile.parent / "downloads"), "prompt_for_download": False}, "https_only_mode_enabled": False, "https_first_balanced_mode_enabled": False, "https_only_mode_auto_enabled": False}), encoding="utf-8")
        self._start()

    def _start(self):
        self.answers, self.sessions, self.gone = {}, {}, set()
        to_chrome, self.to = os.pipe()
        self.back, from_chrome = os.pipe()
        import msvcrt  # only Windows has it
        handles = [msvcrt.get_osfhandle(each) for each in (to_chrome, from_chrome)]
        for handle in handles:
            os.set_handle_inheritable(handle, True)
        startup = subprocess.STARTUPINFO(lpAttributeList={"handle_list": handles})
        self.process = subprocess.Popen([str(CHROME), "--headless=new", "--remote-debugging-pipe", f"--remote-debugging-io-pipes={handles[0]},{handles[1]}", "--enable-unsafe-extension-debugging",
                                         f"--user-data-dir={self.profile}", "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--disable-features=HttpsUpgrades,HttpsFirstBalancedMode,HttpsFirstBalancedModeAutoEnable", "--window-size=1200,900",
                                         "--host-resolver-rules=MAP * 127.0.0.1", "about:blank"], startupinfo=startup, close_fds=True, env={**os.environ, "NEXTBROWSER_CHECK": "1"}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(to_chrome), os.close(from_chrome)
        self.listening = threading.Thread(target=self._listen, args=(self.back,), daemon=True)
        self.listening.start()
        if not self.is_developing:  # else Chrome loads it by itself, as it does for a person
            self.call("Extensions.loadUnpacked", path=str(self.watched))
        self.worker = self.attach(lambda each: each["type"] == "service_worker" and each["url"].startswith(ORIGIN))

    # ─── The debugger ────────────────────────────────────────────────────────

    def _listen(self, back):
        pending = b""
        while True:
            try:
                block = os.read(back, 1 << 16)
            except OSError:
                block = b""
            if not block:
                break
            pending += block
            while b"\0" in pending:
                line, pending = pending.split(b"\0", 1)
                message = json.loads(line)
                if "id" in message:
                    with self.arrived:
                        self.answers[message["id"]] = message
                        self.arrived.notify_all()
                elif message["method"] == "Target.detachedFromTarget":
                    with self.arrived:
                        self.gone.add(message["params"]["sessionId"])
                        self.arrived.notify_all()
                elif message["method"] == "Runtime.bindingCalled":
                    self._to_bridge(message["params"]["payload"])
        with self.arrived:
            self.answers = None
            self.arrived.notify_all()

    def call(self, method, session=None, /, **parameters):
        with self.lock:
            self.last += 1
            number = self.last
            os.write(self.to, json.dumps({"id": number, "method": method, "params": parameters, **({"sessionId": session} if session else {})}).encode() + b"\0")
        with self.arrived:
            # A window that closed, as with the answer to its question, never answers.
            if not self.arrived.wait_for(lambda: self.answers is None or number in self.answers or session in self.gone, 40) or number not in (self.answers or {}):
                raise RuntimeError(f"Chrome did not answer {method}")
            answer = self.answers.pop(number)
        if "error" in answer:
            raise RuntimeError(f"{method}: {answer['error']['message']}")
        return answer["result"]

    def targets(self):
        return self.call("Target.getTargets")["targetInfos"]

    def attach(self, is_wanted, seconds=15):
        target = wait_until(lambda: next((each for each in self.targets() if is_wanted(each)), None), seconds, "Chrome has no such page")["targetId"]
        if target not in self.sessions:
            self.sessions[target] = self.call("Target.attachToTarget", targetId=target, flatten=True)["sessionId"]
        return self.sessions[target]

    def run(self, session, code):
        """What an expression gives in a page, or in the extension."""
        answer = self.call("Runtime.evaluate", session, expression=code, awaitPromise=True, returnByValue=True, userGesture=True)
        if "exceptionDetails" in answer:
            raise RuntimeError(answer["exceptionDetails"].get("exception", {}).get("description", "it failed"))
        return answer["result"].get("value")

    def page(self, part):
        return self.attach(lambda each: each["type"] == "page" and part in each["url"])

    # ─── The bridge ──────────────────────────────────────────────────────────

    def connect(self):
        """Starts the real bridge, as Chrome would. Its pipe is one that no agent of the person looks for, and it watches the files
        that Chrome loaded, which are a copy that a test can change."""
        self.bridge = subprocess.Popen([str(PROGRAM.parent / "nextbrowser.exe"), ORIGIN, "--check", str(self.watched)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.pipe = f"NextBrowser-check-{self.bridge.pid}"
        wait_until(lambda: self.pipe in os.listdir(nexteditor.PIPES), 15, "the bridge has no pipe")
        self.call("Runtime.enable", self.worker)
        wait_until(lambda: self.run(self.worker, "!!globalThis.chrome?.runtime?.id"), 15, "the extension did not start")
        self.call("Runtime.addBinding", self.worker, name="testSend")
        self.run(self.worker, PORT)
        # The one of Chrome fails first, because nothing is in the registry.
        wait_until(lambda: self.ask_page("connect") is not None and self.run(self.worker, "testPorts.length") > 0, 15, "the extension did not connect")
        threading.Thread(target=self._from_bridge, args=(self.bridge,), daemon=True).start()

    def lose_bridge(self):
        """The bridge falls, and the extension hears it as from Chrome."""
        self._end_bridge()
        self.run(self.worker, "testPorts.at(-1).ended.forEach(f => f())")

    def restart(self, is_connected=True):
        """Ends Chrome and starts it again with the same profile. Without the bridge, the extension has only what Chrome itself gives it: no bridge
        that works, as when the person did not run Browser: Connect Chrome."""
        self._end_bridge()
        try:
            self.call("Browser.close")
        except RuntimeError:
            pass  # it closed before it answered
        self.process.wait(20)
        self._close_pipes()
        self._start()
        if is_connected:
            self.connect()

    def develop(self):
        """Turns the mode for developers on. A person has it on, or Chrome does not load the folder. Gives the page of the extensions."""
        settings = self.attach_new("chrome://extensions/")
        self.run(settings, "chrome.developerPrivate.updateProfileConfiguration({inDeveloperMode: true})")
        self.is_developing = True
        return settings

    def load_again(self):
        """Presses the round arrow of the extension in chrome://extensions."""
        settings, old = self.develop(), {each["targetId"] for each in self.targets()}
        self.run(settings, f"chrome.developerPrivate.reload('{ORIGIN.split('/')[2]}', {{failQuietly: true}})")
        self._runs_again(old)

    def load_new_files(self, popup=None):
        """Presses "Load the new files" in the window of the extension, or in this page of it, and waits until the extension runs again by itself."""
        self.develop()
        old = {each["targetId"] for each in self.targets()}
        popup = popup or self.attach_new(ORIGIN + "popup.html")
        wait_until(lambda: self.run(popup, "document.getElementById('state')?.textContent === 'Waiting for you.' && !!document.getElementById('useFiles').getClientRects().length"), 10, "the window does not offer the new files")
        self.run(popup, "document.getElementById('useFiles').click()")
        self._runs_again(old)

    def _runs_again(self, old):
        self.worker = self.attach(lambda each: each["type"] == "service_worker" and each["url"].startswith(ORIGIN) and each["targetId"] not in old, 20)
        self._end_bridge()
        self.connect()

    def attach_new(self, address):
        target = self.call("Target.createTarget", url=address, background=True)["targetId"]
        page = self.attach(lambda each: each["targetId"] == target)

        def is_open():
            try:
                return self.run(page, f"location.href === {json.dumps(address)} && document.readyState === 'complete'")
            except RuntimeError:
                return False  # the one page went and the other came while it was asked
        # A new tab begins with an empty page, which is complete too and has nothing of the extensions.
        wait_until(is_open, 10, "the page did not open")
        return page

    def _end_bridge(self):
        self.bridge.kill()
        self.bridge.wait()
        self.bridge.stdin.close(), self.bridge.stdout.close()

    def _to_bridge(self, text):
        data = text.encode()
        try:
            self.bridge.stdin.write(struct.pack("<I", len(data)) + data)
            self.bridge.stdin.flush()
        except OSError:
            pass  # it has ended

    def _from_bridge(self, bridge):
        while size := bridge.stdout.read(4):
            text = bridge.stdout.read(struct.unpack("<I", size)[0]).decode()
            try:
                self.run(self.worker, f"testPorts.at(-1).heard.forEach(f => f({text}))")
            except RuntimeError:
                return  # Chrome has ended

    def ask_page(self, name, **more):
        """What a person does in the pages of the extension, from its page of settings."""
        if not any(each["url"].startswith(ORIGIN + "settings.html") for each in self.targets()):
            self.call("Target.createTarget", url=ORIGIN + "settings.html", background=True)
        page = self.attach(lambda each: each["url"].startswith(ORIGIN + "settings.html"))
        wait_until(lambda: self.run(page, "document.readyState === 'complete' && !!globalThis.chrome?.runtime?.id"), 10, "the settings did not open")
        return self.run(page, f"chrome.runtime.sendMessage({json.dumps({'ask': name, **more})})")

    def question(self, seconds=20):
        """The window in which the extension asks the person, when it can be answered."""
        page = self.attach(lambda each: "ask.html" in each["url"], seconds)
        wait_until(lambda: self.run(page, "document.getElementById('yes')?.disabled === false"), 10, "the question cannot be answered")
        return page

    def is_asking(self):
        return any("ask.html" in each["url"] for each in self.targets())

    def answer(self, is_yes):
        """Presses a button of the question as a hand does. Returns what it said."""
        page = self.question()
        said = self.run(page, "document.body.innerText")
        box = self.run(page, f"JSON.stringify(document.getElementById('{is_yes if isinstance(is_yes, str) else 'yes' if is_yes else 'no'}').getBoundingClientRect())")
        box = json.loads(box)
        for kind in ("mousePressed", "mouseReleased"):
            try:
                self.call("Input.dispatchMouseEvent", page, type=kind, x=box["x"] + box["width"] / 2, y=box["y"] + box["height"] / 2, button="left", clickCount=1)
            except RuntimeError:
                pass  # its window closes with the answer
        wait_until(lambda: not self.is_asking(), 10, "the question stayed")
        return said

    def picture_of(self, session):
        return base64.b64decode(self.call("Page.captureScreenshot", session, format="png")["data"])

    def close(self):
        if self.bridge:
            self._end_bridge()
        self.process.kill()  # its children see that it is gone and end
        self.process.wait()
        self._close_pipes()
        time.sleep(0.5)

    def _close_pipes(self):
        self.listening.join(5)
        for end in (self.to, self.back):
            try:
                os.close(end)
            except OSError:
                pass


class Pages(SimpleHTTPRequestHandler):
    """The pages of the tests, from memory. Every host of the test leads here."""
    pages = {}
    seen = []

    def do_GET(self):
        Pages.seen.append(f"{self.headers['Host']}{self.path}")
        text = Pages.pages.get(self.path.split("?")[0])
        self.send_response(200 if text is not None else 404)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        if self.path.split("?")[0] == "/file":
            self.send_header("Content-Disposition", "attachment; filename=report.bin")
        self.end_headers()
        self.wfile.write((text or "").encode())

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        self.do_GET()

    def log_message(self, *_):
        pass


def serve():
    server = ThreadingHTTPServer(("127.0.0.1", 0), partial(Pages))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server
