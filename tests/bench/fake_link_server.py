"""The «JeetBot» server as the module sees it: linking an account by a code (device flow), renewing and revoking the
sign-in, the account's profile, and the /obs-microphone namespace over Socket.IO, all on one port, on TLS, served by
uvicorn with certificates of a test authority (or without TLS when given no certificate). It answers as the real server
does unless a test scripts something else, and keeps everything it receives. What it answers on the socket is what
obs_link.json lists, and nothing else can be scripted or sent.

    server = FakeLinkServer(certificate, key).start()
    access, refresh = server.link()                                         # an account that is already linked
    server.script("asr_start", {"ok": False, "error": "asr_unavailable"})   # the next asr_start is answered so
    server.script("asr_start", NO_ANSWER)                                   # or not at all
    server.approve()                                                        # the user allows the newest code
"""
import asyncio
import collections
import json
import secrets
import socket
import threading
import time
import uuid
from pathlib import Path
from typing import NamedTuple
from urllib.parse import parse_qs

import socketio
import uvicorn

NAMESPACE = "/obs-microphone"
NO_ANSWER = object()
# The messages of the socket, byte for byte as the server's own tests read them.
CONTRACT_FILE = Path(__file__).with_name("obs_link.json")
CONTRACT = json.loads(CONTRACT_FILE.read_text())
# The real server's rate guard: a fixed window of one second that drops, without a word, what goes over it.
WINDOW_SECONDS = 1.0
WINDOW_BYTES = 48_000

# the one account there is, with the one channel it owns
CHANNEL = CONTRACT["acks"]["authenticate"]["ok"]["channel"]
PROFILE = {"user_id": 7, "login": CHANNEL["name"],
           "channels": [{"id": CHANNEL["id"], "name": CHANNEL["name"], "platform": "twitch", "language": "ru",
                         "is_owner": True, "permissions": ["*"]}]}
SCOPES = {"profile:read", "microphone:stream"}
DEVICE_GRANT = "urn:ietf:params:oauth:grant-type:device_code"
VERIFICATION_URI = "https://jeetbot.cc/oauth/device"
USER_CODE_ALPHABET = "0123456789ABCDEFGHIJKLMNOPQRSTUV"


class Link(NamedTuple):
    """What a connection proved by `authenticate`."""

    refresh: str | None  # names the link: it outlives every access token
    run_id: str


def check_ack(name, answer):
    """ValueError unless the contract has such an answer to `name`."""
    listed = CONTRACT["acks"][name]
    if answer.get("ok") is True:
        right = set(answer) == set(listed["ok"])
    else:
        right = set(answer) == {"ok", "error"} and answer["error"] in listed.get("errors", [])
    if not right:
        raise ValueError(f"the contract has no such answer to {name}: {answer}")


def check_event(event, data):
    """ValueError unless the contract has such an event. A name it does not list is allowed: the module ignores it."""
    listed = CONTRACT["server_events"].get(event)
    if listed is None:
        return
    right = data in listed if isinstance(listed, list) else set(data) == set(listed)
    if not right:
        raise ValueError(f"the contract has no such {event}: {data}")


class FakeLinkServer:
    def __init__(self, certificate, key, ping_interval=25, ping_timeout=20, ws_ping_interval=20):
        self._certificate, self._key = certificate, key
        self._ws_ping_interval = ws_ping_interval
        self._lock = threading.Lock()
        self._scripts = collections.defaultdict(collections.deque)
        self.events = []  # (time, sid, name, data) of every event with an answer, in order
        self.frames = []  # (time, sid, bytes) of the audio the recognition got
        self.dropped = []  # (time, sid, bytes) of the audio the rate guard dropped
        self.stray = []  # (time, sid, bytes) of the audio that came with no recognition running
        self.sids = []  # namespace connections, in order
        self.gone = []  # the sids that left
        self.requests = []  # (time, path, fields) of every HTTP request, in order
        # what the device flow and the tokens say; a test may change them
        self.interval, self.code_lifetime, self.access_lifetime = 5, 1800, 3600
        self._codes = {}  # device code -> {user_code, client_id, scope, status, expires}
        self._accounts = {}  # refresh token -> {access, expires, client_id}: one for every link
        self._links = {}  # sid -> Link
        self._sessions = {}  # sid -> [start, bytes] of its rate window: the running recognitions
        self.sio = socketio.AsyncServer(async_mode="asgi", ping_interval=ping_interval, ping_timeout=ping_timeout,
                                        cors_allowed_origins="*")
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
                self._links.pop(sid, None)
                self._sessions.pop(sid, None)

        @self.sio.event(namespace=NAMESPACE)
        async def authenticate(sid, data):
            with self._lock:  # a second sign-in ends what the first one started
                self._links.pop(sid, None)
                self._sessions.pop(sid, None)
            answer = await self._answer(sid, "authenticate", data, lambda: self._judge_authenticate(data))
            if answer["ok"]:
                with self._lock:
                    self._links[sid] = Link(self._account_of(data["auth_token"]), data["run_id"])
            return answer

        @self.sio.event(namespace=NAMESPACE)
        async def asr_start(sid, data=None):
            answer = await self._answer(sid, "asr_start", data, lambda: self._judge_start(sid, data))
            if answer["ok"]:
                await self._listen(sid)
            return answer

        @self.sio.event(namespace=NAMESPACE)
        async def asr_stop(sid, data=None):
            answer = await self._answer(sid, "asr_stop", data, lambda: CONTRACT["acks"]["asr_stop"]["ok"])
            with self._lock:
                running = self._sessions.pop(sid, None)
            if running is not None:
                await self._status(sid, {"state": "stopped"})
            return answer

        @self.sio.event(namespace=NAMESPACE)
        async def asr_audio(sid, data):
            now = time.monotonic()
            with self._lock:
                window = self._sessions.get(sid)
                if window is None:
                    self.stray.append((now, sid, bytes(data)))
                    return
                if now - window[0] >= WINDOW_SECONDS:
                    window[:] = [now, 0]
                if window[1] + len(data) > WINDOW_BYTES:
                    self.dropped.append((now, sid, bytes(data)))
                    return
                window[1] += len(data)
                self.frames.append((now, sid, bytes(data)))

    async def _answer(self, sid, name, data, judge):
        """The scripted answer to `name` if there is one, else what `judge` says."""
        with self._lock:
            self.events.append((time.monotonic(), sid, name, data))
            script = self._scripts[name]
            answer = script.popleft() if script else judge()
        if answer is NO_ANSWER:
            await asyncio.sleep(3600)
        return answer

    def _judge_authenticate(self, data):
        def refusal(error):
            return {"ok": False, "error": error}

        token = data.get("auth_token") if isinstance(data, dict) else None
        if not isinstance(token, str) or not token:
            return refusal("token_invalid")
        try:
            uuid.UUID(data["run_id"])
            protocol, entry = data["client"]["protocol"], data["client"]["entry"]
        except (KeyError, TypeError, ValueError, AttributeError):
            return refusal("invalid")
        if type(protocol) is not int or not isinstance(entry, str):
            return refusal("invalid")
        if protocol < CONTRACT["client_events"]["authenticate"]["client"]["protocol"]:
            return refusal("update_required")
        if self._account_of(token) is None:
            return refusal("token_invalid")
        return CONTRACT["acks"]["authenticate"]["ok_no_latest_version"]

    def _judge_start(self, sid, data):
        def refusal(error):
            return {"ok": False, "error": error}

        link = self._links.get(sid)
        rate = CONTRACT["client_events"]["asr_start"]["sample_rate"]
        if link is None or not isinstance(data, dict) or data.get("sample_rate") != rate:
            return refusal("invalid")
        if not self._stands(link):
            return refusal("token_invalid")
        # one microphone per channel: another copy of OBS waits, the same one (by its run_id) takes over
        others = (self._links.get(other) for other in self._sessions if other != sid)
        if sid in self._sessions or any(other and other.run_id != link.run_id for other in others):
            return refusal("busy")
        return CONTRACT["acks"]["asr_start"]["ok"]

    async def _listen(self, sid):
        with self._lock:
            replaced = [other for other in self._sessions if other != sid]
            for other in replaced:
                del self._sessions[other]
            self._sessions[sid] = [0.0, 0]
        for other in replaced:
            await self._status(other, {"state": "error", "error": "taken_over"})
        await self._status(sid, {"state": "listening"})
        # an event no version of the module knows: it has to live with a newer server
        await self.sio.emit("asr_of_a_newer_server", {"text": "ignore me"}, to=sid, namespace=NAMESPACE)

    async def _status(self, sid, data):
        await self.sio.emit("asr_status", data, to=sid, namespace=NAMESPACE)

    def script(self, name, *answers):
        for answer in answers:
            if answer is not NO_ANSWER:
                check_ack(name, answer)
        with self._lock:
            self._scripts[name].extend(answers)

    def names(self):
        with self._lock:
            return [name for _, _, name, _ in self.events]

    def audio(self, sid=None):
        """The frames the recognition got, of one connection or of all."""
        with self._lock:
            return [frame for _, s, frame in self.frames if sid in (None, s)]

    def received(self):
        """Every frame that arrived, recognised or not, in the order of arrival."""
        with self._lock:
            return [frame for _, _, frame in sorted(self.frames + self.dropped + self.stray, key=lambda f: f[0])]

    # ---- the account: the device flow, the tokens, the profile ----

    def link(self, access_token=None):
        """An account linked without the device flow. -> (access token, refresh token)"""
        access, refresh = access_token or secrets.token_urlsafe(24), secrets.token_urlsafe(24)
        with self._lock:
            self._accounts[refresh] = {"access": access, "expires": time.monotonic() + self.access_lifetime,
                                       "client_id": None}
        return access, refresh

    def approve(self):
        """The user allows the newest code."""
        self._decide(status="approved")

    def deny(self):
        self._decide(status="denied")

    def expire_code(self):
        self._decide(expires=0.0)

    def _decide(self, **change):
        with self._lock:
            next(reversed(self._codes.values())).update(change)

    def expire_access_tokens(self):
        """Every access token is too old from now on; the links stay."""
        with self._lock:
            for account in self._accounts.values():
                account["expires"] = 0.0

    def revoke(self):
        """The user disconnects the plugin on the site: every link and every code dies, and a running recognition
        ends."""
        with self._lock:
            self._accounts.clear()
            self._codes.clear()
        self._run(self._end_revoked())

    async def _end_revoked(self):
        with self._lock:
            ended = [sid for sid in self._sessions if not self._stands(self._links.get(sid))]
            for sid in ended:
                del self._sessions[sid]
        for sid in ended:
            await self._status(sid, {"state": "error", "error": "token_invalid"})

    def _stands(self, link):
        """The link is neither revoked nor without an access token; how old the token is does not matter here."""
        return link is not None and (self._accounts.get(link.refresh) or {}).get("access") is not None

    def _account_of(self, access_token):
        """The refresh token of the link a valid access token belongs to, else None."""
        for refresh, account in self._accounts.items():
            if account["access"] == access_token and time.monotonic() < account["expires"]:
                return refresh
        return None

    async def _http(self, scope, receive, send):
        body, more = b"", True
        while more:
            message = await receive()
            body, more = body + message.get("body", b""), message.get("more_body", False)
        fields = {name: values[0] for name, values in parse_qs(body.decode()).items()}
        path = scope["path"]
        with self._lock:
            self.requests.append((time.monotonic(), path, fields))
        status, answer = 404, {"detail": "Not found."}
        if (scope["method"], path) == ("POST", "/o/device-authorization/"):
            status, answer = self._new_code(fields)
        elif (scope["method"], path) == ("POST", "/o/token/"):
            status, answer = self._token(fields)
        elif (scope["method"], path) == ("POST", "/o/revoke_token/"):
            status, answer = 200, None
            with self._lock:
                self._revoke_token(fields.get("token"))
            await self._end_revoked()
        elif (scope["method"], path) == ("GET", "/api/oauth/me/"):
            status, answer = self._me(dict(scope["headers"]).get(b"authorization", b"").decode())
        payload = b"" if answer is None else json.dumps(answer).encode()
        await send({"type": "http.response.start", "status": status,
                    "headers": [(b"content-type", b"application/json"),
                                (b"content-length", str(len(payload)).encode())]})
        await send({"type": "http.response.body", "body": payload})

    def _new_code(self, fields):
        if not fields.get("client_id"):
            return 400, {"error": "invalid_request"}
        scope = fields.get("scope") or "profile:read"
        if not set(scope.split()) <= SCOPES:
            return 400, {"error": "invalid_scope"}
        device_code = secrets.token_urlsafe(24)
        user_code = "".join(secrets.choice(USER_CODE_ALPHABET) for _ in range(8))
        with self._lock:
            self._codes[device_code] = {"user_code": user_code, "client_id": fields["client_id"], "scope": scope,
                                        "status": "pending", "expires": time.monotonic() + self.code_lifetime}
        return 200, {"device_code": device_code, "user_code": user_code, "verification_uri": VERIFICATION_URI,
                     "verification_uri_complete": f"{VERIFICATION_URI}?user_code={user_code}",
                     "expires_in": self.code_lifetime, "interval": self.interval}

    def _token(self, fields):
        with self._lock:
            if fields.get("grant_type") == DEVICE_GRANT:
                return self._exchange_code(fields)
            if fields.get("grant_type") != "refresh_token":
                return 400, {"error": "unsupported_grant_type"}
            refresh = fields.get("refresh_token")
            account = self._accounts.get(refresh)
            if account is None or account["client_id"] not in (None, fields.get("client_id")):
                return 400, {"error": "invalid_grant"}
            # the refresh token stays the same; the access token it gave before is no good any more
            account["access"], account["expires"] = secrets.token_urlsafe(24), time.monotonic() + self.access_lifetime
            return 200, self._tokens(account["access"], refresh)

    def _exchange_code(self, fields):
        code = self._codes.get(fields.get("device_code"))
        if code is None or code["client_id"] != fields.get("client_id"):
            return 400, {"error": "invalid_grant"}
        if time.monotonic() >= code["expires"]:
            return 400, {"error": "expired_token"}
        if code["status"] != "approved":
            return 400, {"error": "access_denied" if code["status"] == "denied" else "authorization_pending"}
        code["expires"] = 0.0  # a code gives tokens once
        access, refresh = secrets.token_urlsafe(24), secrets.token_urlsafe(24)
        self._accounts[refresh] = {"access": access, "expires": time.monotonic() + self.access_lifetime,
                                   "client_id": code["client_id"]}
        return 200, self._tokens(access, refresh, code["scope"])

    def _tokens(self, access, refresh, scope="profile:read microphone:stream"):
        return {"access_token": access, "expires_in": self.access_lifetime, "token_type": "Bearer", "scope": scope,
                "refresh_token": refresh}

    def _revoke_token(self, token):
        """A refresh token takes its link with it; an access token only itself. An unknown one is no error."""
        if self._accounts.pop(token, None) is None:
            for account in self._accounts.values():
                if account["access"] == token:
                    account["access"] = None

    def _me(self, authorization):
        scheme, _, token = authorization.partition(" ")
        with self._lock:
            known = scheme == "Bearer" and self._account_of(token) is not None
        return (200, PROFILE) if known else (401, {"detail": "Authentication credentials were not provided."})

    # ---- running it ----

    def start(self):
        self._socket = socket.socket()
        self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._socket.bind(("127.0.0.1", 0))
        self.port = self._socket.getsockname()[1]
        tls = {"ssl_certfile": str(self._certificate), "ssl_keyfile": str(self._key)} if self._certificate else {}
        app = socketio.ASGIApp(self.sio, other_asgi_app=self._http)
        config = uvicorn.Config(app, **tls, ws="websockets", ws_ping_interval=self._ws_ping_interval,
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
        """To every connection of the namespace. A status that ends the recognition ends it here too."""
        check_event(event, data)

        async def send():
            if event == "asr_status" and data["state"] != "listening":
                with self._lock:
                    self._sessions.clear()
            await self.sio.emit(event, data, namespace=NAMESPACE)

        self._run(send())

    def disconnect_namespace(self):
        """Sends 41/obs-microphone to the newest connection; the engine.io socket stays open."""
        self._run(self.sio.disconnect(self.sids[-1], namespace=NAMESPACE))
