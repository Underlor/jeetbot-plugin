"""The probes (link_probe.cpp and account_probe.cpp: the module's socket and account code in programs of their own, driven
over stdin and stdout) and a TCP proxy that plays the bad networks. All run without OBS."""
import queue
import re
import select
import socket
import subprocess
import threading
import time

PROBE = "/probe/link_probe"
ACCOUNT_PROBE = "/probe/account_probe"
BAD_NET = "/probe/bad_net.so"


class Probe:
    """`lines` holds everything the probe printed so far, `expect` waits for a line to appear. It trusts the authority
    given to it, or with None what the machine trusts."""

    def __init__(self, urls, authority, env=None, token="test-token"):
        trust = {} if authority is None else {"SSL_CERT_FILE": str(authority)}
        self.start([PROBE, token, *urls], dict(trust, **(env or {})))

    def start(self, command, env):
        import os
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, bufsize=1, env=dict(os.environ, **env))
        self.lines = []
        self._new = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()
        self._seen = 0

    def _read(self):
        for line in self.process.stdout:
            line = line.rstrip("\n")
            self.lines.append(line)
            self._new.put(line)
        self._new.put(None)

    def send(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def expect(self, pattern, ceiling=30):
        """The next line, after those already matched, that the pattern is found in. -> the match"""
        end = time.monotonic() + ceiling
        while True:
            while self._seen < len(self.lines):
                line = self.lines[self._seen]
                self._seen += 1
                found = re.search(pattern, line)
                if found:
                    return found
            left = end - time.monotonic()
            assert left > 0 and self.process.poll() is None or self._seen < len(self.lines), (
                f"no line matching {pattern!r} within {ceiling} s; the probe printed:\n" + "\n".join(self.lines[-40:]))
            try:
                self._new.get(timeout=min(max(left, 0), 0.2))
            except queue.Empty:
                pass

    def count(self, pattern):
        return sum(1 for line in list(self.lines) if re.search(pattern, line))

    def quit(self):
        """Ends the probe the way OBS closing does: stop() and exit. -> seconds it took"""
        start = time.monotonic()
        self.send("quit")
        assert self.process.wait(30) == 0, "\n".join(self.lines[-40:])
        return time.monotonic() - start

    def kill(self):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait(10)


class AccountProbe(Probe):
    """The account probe on the file `path`, talking to the given ports on localhost."""

    def __init__(self, path, *ports, env=None):
        self.start([ACCOUNT_PROBE, str(path), *(f"https://localhost:{port}" for port in ports)], env or {})


class Proxy:
    """Forwards TCP to a local port and can stop doing so:
    forward   both directions;
    refuse    new connections are closed at once;
    stall     nothing is read from the client (its sends pile up and block), the server's data still reaches it;
    trickle   the client is read at about 25 kB/s, less than the 32 kB/s its audio takes;
    blackhole nothing moves in either direction and nothing is closed, as when a network dies silently."""

    def __init__(self, port, receive_buffer=None):
        self.mode = "forward"
        self.accepted = 0
        self._target = port
        self._listener = socket.socket()
        if receive_buffer:
            self._listener.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive_buffer)
        self._listener.bind(("127.0.0.1", 0))
        self._listener.listen(16)
        self.port = self._listener.getsockname()[1]
        self._sockets = []
        self._closed = False
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while not self._closed:
            try:
                client, _ = self._listener.accept()
            except OSError:
                return
            if self.mode == "refuse":
                client.close()
                continue
            server = socket.create_connection(("127.0.0.1", self._target))
            self.accepted += 1
            self._sockets += [client, server]
            threading.Thread(target=self._pump, args=(client, server, True), daemon=True).start()
            threading.Thread(target=self._pump, args=(server, client, False), daemon=True).start()

    def _pump(self, source, sink, from_client):
        try:
            while not self._closed:
                if self.mode == "blackhole" or (self.mode == "stall" and from_client):
                    time.sleep(0.02)
                    continue
                if not select.select([source], [], [], 0.05)[0]:
                    continue
                slow = self.mode == "trickle" and from_client
                if slow:
                    time.sleep(0.02)
                data = source.recv(512 if slow else 65536)
                if not data:
                    break
                sink.sendall(data)
        except OSError:
            pass
        for s in (source, sink):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def cut(self):
        """Closes every connection, as a server that went away."""
        for s in self._sockets:
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self._sockets = []

    def close(self):
        self._closed = True
        self.cut()
        self._listener.close()
