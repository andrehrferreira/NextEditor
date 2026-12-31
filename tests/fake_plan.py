"""Stands for Kimi Code, for Grok and for the npm that installs them, by the name of its copy: kimi.py, grok.py or npm.py.

FAKE_PLAN is a folder: npm puts the program there, unless there is a file "no-npm", and `login` puts "<name>-in" there, which is what the
question about the login looks at. `web` is the server of Kimi: it answers the question about the use with the file "kimi-usage", only to who has
TOKEN, and does not come up without that file. A child of it writes the time to "kimi-beat" as long as it lives. Each start adds its arguments to "<name>-asked". A conversation goes to FAKE_PLAN_AGENT.
"""
import http.server
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import time

PACKAGES = {"@moonshot-ai/kimi-code": "kimi.py", "@xai-official/grok": "grok.py"}

TOKEN = "fake-word-that-opens-the-server"


def serve(place, port):
    if not (place / "kimi-usage").is_file():
        print("The server cannot start", file=sys.stderr)
        return 1

    class Usage(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            is_right = self.path == "/api/v1/oauth/usage" and self.headers["Authorization"] == f"Bearer {TOKEN}"
            body = (place / "kimi-usage").read_bytes() if is_right else b"{}"
            self.send_response(200 if is_right else 401)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    http.server.HTTPServer.allow_reuse_address = False
    try:
        server = http.server.HTTPServer(("127.0.0.1", port), Usage)
    except OSError:  # it is in use, and Kimi takes the next one
        return serve(place, port + 1)
    subprocess.Popen([sys.executable, __file__, "beat"])
    while not (place / "kimi-beat").is_file():
        time.sleep(0.02)
    sys.stdout.reconfigure(encoding="utf-8")
    print(f"\n\u2590\u2588\u259b  Kimi server ready  0.29.2\n\nLocal:    http://127.0.0.1:{server.server_port}/#token={TOKEN}\nNetwork:  off\n\nToken:    {TOKEN}\n\nStop:     Ctrl+C", flush=True)
    server.serve_forever()


def main():
    place, name, arguments = Path(os.environ["FAKE_PLAN"]), Path(sys.argv[0]).stem, sys.argv[1:]
    with (place / f"{name}-asked").open("a", encoding="utf-8") as file:
        file.write(" ".join(arguments) + "\n")
    os.environ["FAKE_ACP_BILLING"] = str(place / f"{name}-usage")
    is_in = place / f"{name}-in"
    if name == "npm":
        if (place / "no-npm").exists():
            return 1
        shutil.copyfile(__file__, place / PACKAGES[arguments[-1]])
    elif arguments[0] == "login":
        is_in.touch()
    elif arguments == ["provider", "list"]:
        print("managed:kimi-code  kimi  3 models" if is_in.exists() else "No providers configured.")
    elif arguments == ["models"]:
        print("You are logged in with grok.com." if is_in.exists() else "You are not authenticated.")
    elif arguments[0] == "web":
        return serve(place, int(arguments[arguments.index("--port") + 1]))
    elif arguments == ["beat"]:
        while True:
            (place / "kimi-beat").write_text(str(time.time()), encoding="utf-8")
            time.sleep(0.05)
    else:
        runpy.run_path(os.environ["FAKE_PLAN_AGENT"], run_name="__main__")
    return 0


if __name__ == "__main__":
    sys.exit(main())
