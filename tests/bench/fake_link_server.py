"""The «JeetBot» server as far as the socket goes: the /obs-microphone namespace over Socket.IO on TLS, served by uvicorn
with certificates of a test authority (or without TLS when given no certificate). It answers as the real server does unless a test scripts something else, and keeps
everything it receives.

    server = FakeLinkServer(certificate, key).start()
    server.script("asr_start", {"ok": False, "error": "asr_unavailable"})   # the next asr_start is answered so
    server.script("asr_start", NO_ANSWER)                                   # or not at all
"""
import asyncio
import collections
import socket
import subprocess
import threading
import time
from pathlib import Path

import socketio
import uvicorn

NAMESPACE = "/obs-microphone"
NO_ANSWER = object()
# The real server's rate guard: a fixed window of one second that drops, without a word, what goes over it.
WINDOW_SECONDS = 1.0
WINDOW_BYTES = 48_000

ANSWERS = {
    "authenticate": {"ok": True, "channel": {"id": 42, "name": "streamer"}, "latest_version": None},
    "asr_start": {"ok": True, "error": None},
    "asr_stop": {"ok": True, "error": None},
}


def make_certificates(folder, names="DNS:localhost,DNS:link.test,DNS:second.test,IP:127.0.0.1", prefix=""):
    """A new test authority and a server certificate it signed. -> (authority.pem, server.pem, server.key)"""
    folder = Path(folder)
    ca, ca_key = folder / f"{prefix}ca.pem", folder / f"{prefix}ca.key"
    cert, key, request = folder / f"{prefix}server.pem", folder / f"{prefix}server.key", folder / f"{prefix}server.csr"
    extensions = folder / f"{prefix}server.ext"
    extensions.write_text(f"subjectAltName={names}\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n")

    def openssl(*args):
        subprocess.run(["openssl", *map(str, args)], check=True, capture_output=True)

    openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", f"/CN={prefix}test authority",
            "-keyout", ca_key, "-out", ca)
    openssl("req", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=localhost", "-keyout", key, "-out", request)
    openssl("x509", "-req", "-days", "2", "-in", request, "-CA", ca, "-CAkey", ca_key, "-set_serial", "1",
            "-extfile", extensions, "-out", cert)
    return ca, cert, key


class FakeLinkServer:
    def __init__(self, certificate, key, ping_interval=25, ping_timeout=20, ws_ping_interval=20):
        self._certificate, self._key = certificate, key
        self._ws_ping_interval = ws_ping_interval
        self._lock = threading.Lock()
        self._scripts = collections.defaultdict(collections.deque)
        self._windows = {}  # sid -> [start, bytes]
        self.events = []  # (time, sid, name, data) of every event with an answer, in order
        self.frames = []  # (time, sid, bytes) of the audio the rate guard let through
        self.dropped = []  # (time, sid, bytes) of the audio the rate guard dropped
        self.sids = []  # namespace connections, in order
        self.gone = []  # the sids that left
        self.sio = socketio.AsyncServer(async_mode="asgi", ping_interval=ping_interval, ping_timeout=ping_timeout)
        self._register()

    def _register(self):
        @self.sio.event(namespace=NAMESPACE)
        async def connect(sid, environ, auth=None):
            with self._lock:
                self.sids.append(sid)

        @self.sio.event(namespace=NAMESPACE)
        async def disconnect(sid, reason=None):
            with self._lock:
                self.gone.append(sid)

        @self.sio.event(namespace=NAMESPACE)
        async def authenticate(sid, data):
            return await self._answer(sid, "authenticate", data)

        @self.sio.event(namespace=NAMESPACE)
        async def asr_start(sid, data=None):
            answer = await self._answer(sid, "asr_start", data)
            if answer.get("ok"):
                await self.sio.emit("asr_status", {"state": "listening"}, to=sid, namespace=NAMESPACE)
            return answer

        @self.sio.event(namespace=NAMESPACE)
        async def asr_stop(sid, data=None):
            return await self._answer(sid, "asr_stop", data)

        @self.sio.event(namespace=NAMESPACE)
        async def asr_audio(sid, data):
            now = time.monotonic()
            with self._lock:
                window = self._windows.get(sid)
                if window is None or now - window[0] >= WINDOW_SECONDS:
                    window = self._windows[sid] = [now, 0]
                if window[1] + len(data) > WINDOW_BYTES:
                    self.dropped.append((now, sid, bytes(data)))
                    return
                window[1] += len(data)
                self.frames.append((now, sid, bytes(data)))

    async def _answer(self, sid, name, data):
        with self._lock:
            self.events.append((time.monotonic(), sid, name, data))
            script = self._scripts[name]
            answer = script.popleft() if script else ANSWERS[name]
        if answer is NO_ANSWER:
            await asyncio.sleep(3600)
        return answer

    def script(self, name, *answers):
        with self._lock:
            self._scripts[name].extend(answers)

    def names(self):
        with self._lock:
            return [name for _, _, name, _ in self.events]

    def audio(self, sid=None):
        """The frames that passed the rate guard, of one connection or of all."""
        with self._lock:
            return [frame for _, s, frame in self.frames if sid in (None, s)]

    def received(self):
        """Every frame that arrived, dropped by the rate guard or not, in the order of arrival."""
        with self._lock:
            return [frame for _, _, frame in sorted(self.frames + self.dropped, key=lambda f: f[0])]

    def start(self):
        self._socket = socket.socket()
        self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._socket.bind(("127.0.0.1", 0))
        self.port = self._socket.getsockname()[1]
        tls = {"ssl_certfile": str(self._certificate), "ssl_keyfile": str(self._key)} if self._certificate else {}
        config = uvicorn.Config(socketio.ASGIApp(self.sio), **tls, ws="websockets", ws_ping_interval=self._ws_ping_interval,
                                ws_ping_timeout=20, lifespan="off", log_level="warning", timeout_graceful_shutdown=1)
        self._server = uvicorn.Server(config)
        self._loop = asyncio.new_event_loop()
        self._thread = threading.Thread(
            target=self._loop.run_until_complete, args=(self._server.serve(sockets=[self._socket]),), daemon=True)
        self._thread.start()
        deadline = time.monotonic() + 30
        while not self._server.started:
            assert self._thread.is_alive() and time.monotonic() < deadline, "the fake server did not start"
            time.sleep(0.02)
        return self

    def stop(self):
        self._server.should_exit = True
        self._server.force_exit = True
        self._thread.join(10)
        self._socket.close()

    def _run(self, coroutine):
        return asyncio.run_coroutine_threadsafe(coroutine, self._loop).result(10)

    def emit(self, event, data):
        """To every connection of the namespace."""
        self._run(self.sio.emit(event, data, namespace=NAMESPACE))

    def disconnect_namespace(self):
        """Sends 41/obs-microphone to the newest connection; the engine.io socket stays open."""
        self._run(self.sio.disconnect(self.sids[-1], namespace=NAMESPACE))
