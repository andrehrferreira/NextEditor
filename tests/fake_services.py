"""An AI service on this computer, for the tests: it speaks as the images of OpenAI do and answers what the test tells it to. Meshy,
Tripo and ElevenLabs below answer each path as their documentation says.

    server = FakeService(self)            # ends with the test
    server.answers = [REFUSED, picture()] # one for each request, and the last one again
    server.address                        # "http://127.0.0.1:<port>/"
    server.asked                          # each request: path, headers and body
"""
import base64
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import struct
import threading
import time
import zlib


def png(shade=120, side=4):
    """A picture in one grey."""
    def part(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
    rows = (b"\0" + bytes([shade] * side)) * side
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 0, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")


def picture(data=None, seconds=0):
    return {"status": 200, "body": {"created": 1, "data": [{"b64_json": base64.b64encode(data or png()).decode()}]}, "seconds": seconds}


def error(status, message, after=None):
    return {"status": status, "body": {"error": {"message": message}}, "headers": {"retry-after": str(after)} if after else {}}


def glb():
    """A 3D model with nothing in it."""
    scene = b'{"asset":{"version":"2.0"}}  '
    return struct.pack("<4sIIII", b"glTF", 2, 20 + len(scene), len(scene), 0x4E4F534A) + scene


MP3 = b"ID3\x04\0\0\0\0\0\0 a sound"


def meshy(service, looks=1, credits=970, failed=None):
    """Answers for a FakeService: a task that is done after so many looks, or that failed."""
    left = [looks]

    def answer(asked):
        path = asked["path"]
        if path.endswith("/balance"):
            return {"status": 200, "body": {"balance": credits, "monthly_credits": credits, "permanent_credits": 0, "monthly_resets_at": None}}
        if path.endswith(".glb"):
            return {"status": 200, "body": glb()}
        task = {"id": "018a-7", "type": "text-to-3d", "status": "PENDING", "task_error": None, "consumed_credits": 30, "output": None}
        if "/tasks/" not in path:
            return {"status": 202, "body": task, "headers": {"Retry-After": "1"}}
        left[0] -= 1
        if left[0] >= 0:
            return {"status": 200, "body": {**task, "status": "IN_PROGRESS"}, "headers": {"Retry-After": "1"}}
        if failed:
            return {"status": 200, "body": {**task, "status": "FAILED", "consumed_credits": 0, "task_error": failed}}
        return {"status": 200, "body": {**task, "status": "SUCCEEDED", "output": {"model_urls": {"glb": service.address + "files/door.glb"}}}}
    return answer


def tripo(service, credits=500):
    def answer(asked):
        path = asked["path"]
        if path.endswith("/balance"):
            return {"status": 200, "body": {"code": 0, "data": {"balance": credits, "frozen": 0}}}
        if path.endswith(".glb"):
            return {"status": 200, "body": glb()}
        if path.endswith("/files"):
            uploads = sum(each["path"].endswith("/files") for each in service.asked)
            return {"status": 200, "body": {"code": 0, "data": {"file_token": f"file_{uploads}"}}}
        task = {"task_id": "123e-4", "type": "image_to_model", "status": "queued"}
        if "/tasks/" in path:
            task |= {"status": "success", "credits_consumed": 25, "output": {"model_url": service.address + "files/door.glb"}}
        return {"status": 200, "body": {"code": 0, "status": "success", "data": task}}
    return answer


def elevenlabs(used=2500, limit=10000, problem=None):
    def answer(asked):
        if asked["path"].endswith("/subscription"):
            return {"status": 200, "body": {"character_count": used, "character_limit": limit, "max_credit_limit_extension": 0}}
        return problem or {"status": 200, "body": MP3, "headers": {"Content-Type": "audio/mpeg"}}
    return answer


def chat(text, end="stop", cost=None):
    """An answer of a chat, as OpenRouter and Kimi write it."""
    usage = {"prompt_tokens": 900, "completion_tokens": 40, **({"cost": cost} if cost else {})}
    return {"status": 200, "body": {"choices": [{"index": 0, "finish_reason": end, "message": {"role": "assistant", "content": text}}], "usage": usage}}


def decisions(asked):
    """Jev, which says yes to everything and takes the first of a list."""
    def one(question):
        if question["type"] == "choice":
            return {"type": "choice", "choice": next(iter(question["criteria"])), "confidence": 0.8, "probabilities": {}}
        return {"type": "noul", "noul": 0.9}
    return {"status": 200, "body": {"answers": {name: one(each) for name, each in json.loads(asked["body"])["questions"].items()}, "usage": {"input_tokens": 100, "output_tokens": 5}}}


class FakeService:
    def __init__(self, test):
        self.answers, self.asked = [picture()], []
        service = self

        class Handler(BaseHTTPRequestHandler):
            def answer(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                service.asked.append({"path": self.path, "headers": {name.lower(): value for name, value in self.headers.items()}, "body": body})
                answer = service.answers.pop(0) if len(service.answers) > 1 else service.answers[0]
                if callable(answer):
                    answer = answer(service.asked[-1])
                time.sleep(answer.get("seconds", 0))
                data = answer.get("body", b"")
                data = data if isinstance(data, bytes) else json.dumps(data).encode()
                try:
                    self.send_response(answer["status"])
                    for name, value in {"Content-Length": len(data), **answer.get("headers", {})}.items():
                        self.send_header(name, str(value))
                    self.end_headers()
                    self.wfile.write(data)
                except OSError:
                    pass  # who asked is gone

            do_GET = do_POST = answer

            def log_message(self, *_):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.address = f"http://127.0.0.1:{self.server.server_address[1]}/"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        test.addCleanup(self.server.server_close)
        test.addCleanup(self.server.shutdown)

    def keys(self):
        """What came in the header of the key, for each request."""
        return [each["headers"].get("authorization") or each["headers"].get("xi-api-key") for each in self.asked]

    def paths(self):
        return [each["path"] for each in self.asked]
