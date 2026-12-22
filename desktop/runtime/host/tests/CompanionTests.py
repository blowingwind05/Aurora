# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the native fixture over Windows pipes and mutually authenticated TCP."""
import base64
import concurrent.futures
import ctypes
from ctypes import wintypes
import msvcrt
import hashlib
import json
import os
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import unittest
import uuid
import threading
import zlib

EXE, OPENSSL = sys.argv[1:3]
del sys.argv[1:3]
LIMIT = 256 * 1024


def open_pipe(name, identification=0x10000):
    # Match WindowsClipboardPipeClient's static identification context at connect.
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                   wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.CreateFileW.restype = wintypes.HANDLE
    handle = kernel.CreateFileW(name, 0xc0000000, 0, None, 3, 0x100000 | identification, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    return os.fdopen(msvcrt.open_osfhandle(handle, os.O_RDWR | os.O_BINARY), "r+b", buffering=0)


class Connection:
    def __init__(self, port, context):
        raw = socket.create_connection(("127.0.0.1", port), timeout=5)
        try:
            self.sock = context.wrap_socket(raw, server_hostname="localhost")
        except BaseException:
            raw.close()
            raise
        self.reader = self.sock.makefile("rb")

        self.upgraded = False

    def headers(self):
        status = int(self.reader.readline().split()[1])
        headers = {}
        while True:
            line = self.reader.readline()
            if line == b"\r\n":
                return status, headers
            key, value = line.split(b":", 1)
            headers[key.lower()] = value.strip()

    def upgrade(self):
        if self.upgraded:
            return
        key = base64.b64encode(os.urandom(16))
        self.sock.sendall(b"GET /rpc HTTP/1.1\r\nHost: localhost\r\nConnection: Upgrade\r\n"
                          b"Upgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: "
                          + key + b"\r\n\r\n")
        status, headers = self.headers()
        digest = hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest()
        assert status == 101 and headers[b"sec-websocket-accept"] == base64.b64encode(digest)
        self.upgraded = True

    @staticmethod
    def frame(data, opcode=0x81):
        n = len(data)
        prefix = bytes([n | 128]) if n < 126 else (
            b"\xfe" + n.to_bytes(2, "big") if n <= 65535 else b"\xff" + n.to_bytes(8, "big"))
        mask = os.urandom(4)
        return bytes([opcode]) + prefix + mask + bytes(v ^ mask[i % 4] for i, v in enumerate(data))

    def send(self, data):
        self.upgrade()
        self.sock.sendall(self.frame(data))

    def message(self):
        opcode, n = self.reader.read(2)
        assert opcode == 129 and n < 128
        if n >= 126:
            n = int.from_bytes(self.reader.read(2 if n == 126 else 8), "big")
        data = self.reader.read(n)
        assert len(data) == n and not data.endswith(b"\n")
        return json.loads(data)

    def rpc(self, method, **params):
        self.send(json.dumps({"jsonrpc": "2.0", "id": 1, "method": method,
                              "params": params}).encode())
        return self.message()

    def bulk(self, session, item, body=None, length=None):
        method = "GET" if body is None else "PUT"
        size = len(body or b"") if length is None else length
        self.sock.sendall((f"{method} /clipboard/{item} HTTP/1.1\r\nHost: localhost\r\n"
                           f"X-Aurora-Session: {session}\r\nConnection: close\r\n"
                           f"Content-Type: application/octet-stream\r\nContent-Length: {size}\r\n\r\n").encode()
                          + (body or b""))
        if length is not None:
            return
        status, headers = self.headers()
        assert headers[b"connection"] == b"close"
        data = self.reader.read(int(headers[b"content-length"]))
        if status == 200:
            assert headers[b"content-type"] == (b"application/json" if body is not None else b"application/octet-stream")
        return status, data

    def close(self):
        self.reader.close()
        self.sock.close()


class CompanionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(dir=Path.cwd())
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        creds = cls.root / "credentials"
        creds.mkdir()
        config = cls.root / "fixture.cnf"
        config.write_text("[req]\ndistinguished_name=dn\n[dn]\n")
        for name in ("localhost", "paired", "stranger", "expired"):
            cert, key = cls.root / (name + ".pem"), cls.root / (name + ".key")
            subprocess.run([OPENSSL, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                            "-config", str(config), "-subj", "/CN=" + name, "-days", "2",
                            "-out", str(cert), "-keyout", str(key)], check=True, capture_output=True)
        (creds / "cacert.pem").write_bytes((cls.root / "localhost.pem").read_bytes())
        (creds / "cakey.pem").write_bytes((cls.root / "localhost.key").read_bytes())
        subprocess.run([OPENSSL, "x509", "-in", str(cls.root / "expired.pem"),
                        "-signkey", str(cls.root / "expired.key"), "-days", "-1",
                        "-out", str(cls.root / "old.pem")], check=True, capture_output=True)
        (cls.root / "old.pem").replace(cls.root / "expired.pem")
        cls.server = subprocess.Popen([EXE, str(cls.root)], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, text=True)
        cls.addClassCleanup(cls.stop_server, cls.server)
        cls.port = int(cls.server.stdout.readline())
        cls.pipe = rf"\\.\pipe\AuroraHostCompanion.Clipboard.v1.Test.{cls.server.pid}"

    @staticmethod
    def stop_server(server):
        if server.poll() is None:
            server.stdin.write("stop\n")
            server.stdin.flush()
            try:
                code = server.wait(timeout=6)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
                raise
            if code:
                raise RuntimeError(f"fixture exited with {code}")
        server.stdin.close()
        server.stdout.close()

    def state(self, name="paired", **flags):
        names = name if isinstance(name, tuple) else (name,)
        doc = {"root": {"named_devices": [
            {"cert": (self.root / (n + ".pem")).read_text(), "enabled": "true", **flags} for n in names]}}
        tmp = self.root / "state.new"
        tmp.write_text(json.dumps(doc))
        tmp.replace(self.root / "sunshine_state.json")

    def control(self, command):
        self.server.stdin.write(command + "\n")
        self.server.stdin.flush()
        self.assertEqual(self.server.stdout.readline(), "ok\n")

    def setUp(self):
        self.state()
        self.control("grant")
        self.control("ordinary")
        self.control("focus-unsupported")

    def connect(self, name="paired", port=None):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.load_verify_locations(str(self.root / "localhost.pem"))
        if name:
            ctx.load_cert_chain(self.root / (name + ".pem"), self.root / (name + ".key"))
        conn = Connection(port or self.port, ctx)
        self.addCleanup(conn.close)
        return conn

    def rejected(self, name):
        try:
            conn = self.connect(name)
            self.assertEqual(conn.reader.read(1), b"")
        except (ssl.SSLError, ConnectionResetError, ConnectionAbortedError):
            pass

    def test_request_history(self):
        conn = self.connect()
        log = self.root / f"{self.server.pid}.log"
        self.assertIn("error", conn.rpc("untrusted-method-do-not-log"))
        for _ in range(66):
            self.assertIn("result", conn.rpc("system.capabilities"))
        for state in ("ordinary", "session-locked", "locked", "session-unlocked", "denied"):
            self.control(state)
            self.assertIn("result", conn.rpc("system.lockState"))
        conn.send(b'{"jsonrpc":"2.0","method":"system.capabilities"}')
        self.assertEqual(conn.rpc("system.power", action="untrusted-param-do-not-log")["error"]["code"], -32602)
        until = time.monotonic() + 5
        while time.monotonic() < until:
            try:
                history = log.read_text()
                if ("handled code=-32602" in history and "notification.no_reply" in history
                        and history.endswith("reply.written code=0\n") and len(history.splitlines()) == 128):
                    break
            except (FileNotFoundError, PermissionError):
                pass
            time.sleep(0.05)
        else:
            self.fail("missing local request history")
        self.assertNotIn("do-not-log", history)
        self.assertNotIn(socket.gethostname(), history)
        self.assertIn("handled code=0", history)
        self.assertRegex(history, r"#(\d+) system\.power code=0\n[^\n]*#\1 handled code=-32602")
        for state in ("unlocked", "locked_default", "locked", "unlocked_desktop_pending", "unknown"):
            self.assertRegex(history, r"#(\d+) system\.lockState code=0\n[^\n]*#\1 state\." + state
                             + r" code=0\n[^\n]*#\1 handled code=0\n[^\n]*#\1 reply\.written code=0")
        self.assertRegex(history, r"#(\d+) system\.capabilities code=0\n[^\n]*#\1 handled code=0\n"
                         r"[^\n]*#\1 notification\.no_reply code=0")

    def test_mtls(self):
        self.assertEqual(self.connect().rpc("ping")["result"]["protocol"], "AURORA/AGENT/1")
        self.rejected(None)
        self.rejected("stranger")
        self.state("expired")
        self.rejected("expired")
        with socket.create_connection(("127.0.0.1", self.port), timeout=4) as sock:
            sock.sendall(b'{"jsonrpc":"2.0","auth":true,"method":"ping"}\n')
            try:
                self.assertNotIn(b"protocol", sock.recv(4096))
            except ConnectionResetError:
                pass

    def test_grants(self):
        conn = self.connect()
        conn.rpc("ping")
        self.control("age")
        self.assertIn("result", conn.rpc("ping"))
        self.rejected("paired")
        self.control("expire")
        self.assertEqual(conn.reader.read(1), b"")

    def test_live_pairing(self):
        for flags in ({"enabled": False}, {"aurora_unpaired": "true"}):
            with self.subTest(flags=flags):
                self.state()
                conn = self.connect()
                self.assertIn("result", conn.rpc("ping"))
                self.state(**flags)
                self.assertEqual(conn.rpc("ping")["error"]["code"], -32001)
                self.assertEqual(conn.reader.read(1), b"")
                self.rejected("paired")

    def test_connection_limit(self):
        clients = [self.connect() for _ in range(32)]
        for conn in clients:
            self.assertIn("result", conn.rpc("ping"))
        self.rejected("paired")
        clients[0].close()

    def test_deadlines(self):
        idle = self.connect()
        self.assertIn("result", idle.rpc("ping"))
        idle.sock.settimeout(68)
        began = time.monotonic()
        partial = self.connect()
        partial.upgrade()
        packet = partial.frame(b'{"jsonrpc":"2.0","method":"ping"}')
        partial.sock.sendall(packet[:10])
        time.sleep(8)
        partial.sock.sendall(packet[10:15])
        partial.sock.settimeout(10)
        self.assertEqual(partial.reader.read(1), b"")
        self.assertGreater(time.monotonic() - began, 14)
        self.assertLess(time.monotonic() - began, 18)
        self.assertEqual(idle.reader.read(1), b"")
        self.assertGreater(time.monotonic() - began, 58)
        self.assertLess(time.monotonic() - began, 66)

    def test_protocol(self):
        conn = self.connect()
        cap = conn.rpc("system.capabilities")["result"]
        self.assertEqual(cap["features"], ["clipboard", "files", "lockState", "power", "clipboardV3"])
        self.assertEqual((cap["os"], cap["arch"], cap["agentVersion"]), ("windows", "amd64", "0.8.0"))
        self.assertTrue(cap["hostname"])
        self.assertFalse(conn.sock.session.has_ticket)
        self.assertEqual(conn.rpc("terminal.open")["error"], {"code": -32601, "message": "terminal feature disabled"})
        for desktop, locked, supported in (("ordinary", False, True), ("locked", True, True), ("denied", False, False)):
            self.control(desktop)
            self.assertEqual(conn.rpc("system.lockState")["result"],
                             {"locked": locked, "sessionStateKnown": desktop != "denied", "supported": supported})
        for action in ("lock", "sleep", "restart", "shutdown"):
            self.assertEqual(conn.rpc("system.power", action=action, dryRun=True)["result"],
                             {"action": action, "accepted": True})
        self.assertEqual(conn.rpc("system.power", action="shutdown", dryRun="true")["error"]["code"], -32602)

    def test_session_desktop_disagreement(self):
        conn = self.connect()
        for step, locked, supported in (
            ("ordinary", False, True),
            ("session-locked", True, False),
            ("session-unknown", False, False),
            ("locked", True, True),
            ("session-unlocked", False, False),
            ("ordinary", False, True),
        ):
            with self.subTest(step=step):
                self.control(step)
                expected = {"locked": locked, "sessionStateKnown": step != "session-unknown",
                            "supported": supported}
                if step == "session-locked":
                    expected["lockCurtain"] = True
                self.assertEqual(conn.rpc("system.lockState")["result"], expected)

    def test_lock_focus(self):
        conn = self.connect()
        self.control("locked")
        for mode, extra in (
                ("focus-unsupported", {}),
                ("focus-curtain", {"focusSupported": True, "passwordFocused": False}),
                ("focus-password", {"focusSupported": True, "passwordFocused": True})):
            with self.subTest(mode=mode):
                self.control(mode)
                self.assertEqual(conn.rpc("system.lockState")["result"],
                                 {"locked": True, "sessionStateKnown": True, "supported": True, **extra})
        self.control("ordinary")
        self.assertEqual(conn.rpc("system.lockState")["result"],
                         {"locked": False, "sessionStateKnown": True, "supported": True})
        self.control("console-locked")
        self.assertEqual(conn.rpc("system.lockState")["result"],
                         {"locked": True, "sessionStateKnown": True, "supported": False, "lockCurtain": True})
        self.control("denied")
        self.assertEqual(conn.rpc("system.lockState")["result"],
                         {"locked": False, "sessionStateKnown": False, "supported": False})
        self.control("ordinary")
        self.control("console-unlocked")
        self.assertEqual(conn.rpc("system.lockState")["result"],
                         {"locked": False, "sessionStateKnown": True, "supported": True})

    def test_fatal_frames(self):
        for frame, code in ((b"POST / HTTP/1.1\r\n", -32700), (b"[]\n", -32600),
                            (b'{"jsonrpc":"2.0","method":"ping"}\x00junk\n', -32700),
                            (b'{"method":"ping"}\n', -32600), (b" " * (4 * 1024 * 1024 + 1), None)):
            with self.subTest(length=len(frame)):
                conn = self.connect()
                if code is None:
                    conn.upgrade()
                    conn.sock.sendall(b"\x81\xff" + len(frame).to_bytes(8,"big") + os.urandom(4))
                else:
                    conn.send(frame)
                    self.assertEqual(conn.message()["error"]["code"], code)
                self.assertEqual(conn.reader.read(1), b"")

    def test_files(self):
        conn = self.connect()
        data = b"abc" * 87000
        encoded = base64.b64encode(data).decode()
        self.assertEqual(conn.rpc("fs.upload", path="test.txt", dataBase64=encoded, truncate=True)["result"],
                         {"written": len(data), "totalSize": len(data)})
        result = conn.rpc("fs.download", path="test.txt", maxBytes=LIMIT)["result"]
        self.assertEqual(result["dataBase64"], encoded)
        self.assertEqual(result["sha256"], hashlib.sha256(data).hexdigest())
        self.assertIn("test.txt", [e["name"] for e in conn.rpc("fs.list", path=".")["result"]["entries"]])
        self.assertEqual(conn.rpc("fs.upload", path="test.txt", offset=len(data), dataBase64="ZA==")
                         ["result"]["totalSize"], len(data) + 1)
        self.assertEqual(conn.rpc("fs.download", path="test.txt", offset=len(data))["result"]["dataBase64"], "ZA==")
        for path in ("../escape", r"..\escape", "test.txt:stream", "C:/outside", "CON", "a.", "/outside", ""):
            self.assertIn("error", conn.rpc("fs.upload", path=path, dataBase64=""))
        self.assertIn("error", conn.rpc("fs.upload", path="invalid", dataBase64="&"))
        self.assertIn("error", conn.rpc("fs.download", path="test.txt", maxBytes=LIMIT + 1))
        self.assertIn("error", conn.rpc("fs.upload", path="huge", dataBase64=base64.b64encode(b"z" * (LIMIT+1)).decode()))
        share = self.root / "Downloads/AuroraShare"
        link = share / "hardlink"
        os.link(self.root / "paired.pem", link)
        self.assertIn("error", conn.rpc("fs.download", path="hardlink"))
        junction = share / "junction"
        subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(junction), str(self.root)],
                       check=True, capture_output=True)
        self.assertIn("error", conn.rpc("fs.download", path="junction/paired.pem"))
        self.assertIn("error", conn.rpc("fs.upload", path="junction/outside", dataBase64=""))
        self.assertFalse((self.root / "outside").exists())

    def test_clipboard(self):
        conn = self.connect()
        self.assertEqual(conn.rpc("clipboard.get")["error"]["message"], "desktop clipboard bridge unavailable")
        text = "clipboard \U0001f600\nsecond line"
        with open_pipe(self.pipe) as bridge, concurrent.futures.ThreadPoolExecutor(1) as pool:
            def respond():
                for index, method in enumerate(("clipboard.set", "clipboard.get", "clipboard.get")):
                    request = json.loads(bridge.readline())
                    self.assertEqual(request["method"], method)
                    reply = {"id": request["id"], "ok": True}
                    if method == "clipboard.set":
                        self.assertEqual(request["text"], text)
                    elif index == 1:
                        reply.update(ok=False, error="clipboard is busy")
                    else:
                        reply["text"] = text
                    bridge.write(json.dumps(reply).encode() + b"\n")
            worker = pool.submit(respond)
            # Connection admission happens on the pipe thread.
            deadline = time.monotonic() + 4
            while True:
                result = conn.rpc("clipboard.set", text=text)
                if "result" in result or time.monotonic() > deadline:
                    break
                time.sleep(.01)
            self.assertEqual(result.get("result"), {"ok": True}, result)
            self.assertIn("error", conn.rpc("clipboard.set", text="x" * (LIMIT + 1)))
            self.assertIn("error", conn.rpc("clipboard.set", text="a\0b"))
            self.assertEqual(conn.rpc("clipboard.get")["error"], {"code": -32000, "message": "clipboard is busy"})
            self.assertEqual(conn.rpc("clipboard.get")["result"], {"text": text})
            worker.result(timeout=3)
            for mode in ("session-locked", "session-unknown", "locked", "denied"):
                self.control(mode)
                self.assertEqual(conn.rpc("clipboard.get")["error"],
                                 {"code": -32000, "message": "clipboard unavailable while screen is locked"})
                self.assertEqual(conn.rpc("clipboard.set", text="test")["error"]["code"], -32000)

    def test_websocket(self):
        conn = self.connect()
        conn.upgrade()
        conn.sock.sendall(conn.frame(b'{"jsonrpc":"2.0",', 1) + conn.frame(b"x", 137)
                          + conn.frame(b'"method":"ping","id":42}', 128))
        self.assertEqual(conn.reader.read(3), b"\x8a\x01x")
        self.assertEqual(conn.message()["id"], 42)
        conn.sock.sendall(b"\x81\x02{}")  # unmasked
        self.assertEqual(conn.reader.read(1), b"")

    def test_clipboard_sync(self):
        first, second = self.connect(), self.connect()
        self.assertIn("error", first.rpc("clipboard.close", scope="peer"))
        self.assertIn("error", first.rpc("clipboard.sync"))
        self.assertIn("error", self.connect().rpc("clipboard.sync", pad="x" * (3 * 1024 * 1024)))
        def png_chunk(kind, data):
            return len(data).to_bytes(4,"big") + kind + data + zlib.crc32(kind+data).to_bytes(4,"big")

        header = b"\x00\x00\x04\x00"*2 + b"\x08\x02\0\0\0"
        pixels = zlib.compress((b"\0" + b"x"*3072)*1024, level=0)
        photo = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR",header) +
                 png_chunk(b"IDAT",pixels) + png_chunk(b"IEND",b""))
        text = "Clipboard \U0001F600\n"
        local = str(uuid.uuid4())
        remote = str(uuid.uuid4())
        manifest = [{"path":"a","dir":False,"size":1048575},{"path":"b","dir":False,"size":4}]
        pending = []
        scopes, closed = [], []
        received = []
        source = {}
        file_bytes = b"x"*1048576 + b"abc"
        done = threading.Event()
        decoding = threading.Event()
        resume = threading.Event()
        with open_pipe(self.pipe) as bridge:
            def respond():
                while len(closed) < 2:
                    data = bytearray()
                    while b"\n" not in data:
                        part = bridge.read(65536)
                        self.assertTrue(part)
                        data.extend(part)
                    header, _, raw = data.partition(b"\n")
                    req = json.loads(header)
                    self.assertTrue(req["binary"])
                    while len(raw) < req["length"]:
                        part = bridge.read(req["length"]-len(raw))
                        self.assertTrue(part)
                        raw.extend(part)
                    self.assertEqual(len(raw),req["length"])
                    outgoing = b""
                    scope = req["scope"]
                    result = {"ok": True}
                    params = req.get("params", {})
                    if req["method"] == "clipboard.close":
                        closed.append(scope)
                    elif params.get("stop"):
                        scopes.append(scope)
                        result["offer"] = {"id":local,"kind":"text","size":6,"inline":"c2VjcmV0"}
                    elif params.get("offer"):
                        offer = params["offer"]
                        if offer["kind"] == "text":
                            self.assertEqual(base64.b64decode(offer["inline"]), text.encode())
                            result["applied"] = offer["id"]
                        elif offer["kind"] == "files":
                            self.assertEqual(offer["entries"], manifest)
                            result["offered"] = offer["id"]
                        else:
                            self.assertNotIn("inline", offer)
                            result["pull"] = offer["id"]
                    elif "chunk" in params:
                        chunk = params["chunk"]
                        self.assertEqual(set(chunk),{"id","offset"})
                        if chunk["id"] == remote:
                            self.assertEqual(chunk["offset"],0)
                            self.assertEqual(raw,photo)
                            decoding.set()
                            self.assertTrue(resume.wait(4))
                        else:
                            self.assertEqual(chunk["offset"],sum(map(len,received[1:])))
                            self.assertLessEqual(len(raw),1048576)
                        received.append(raw)
                        if chunk["id"] == remote or sum(map(len,received[1:])) == len(file_bytes):
                            result["applied"] = chunk["id"]
                    elif params.get("pull"):
                        self.assertEqual(params["pull"],local)
                        blob = source[local]
                        result["chunk"] = {"id":local,"offset":0}
                        outgoing = blob if blob == photo else blob[:1048576]
                        if len(outgoing) < len(blob):
                            pending.append({"chunk":{"id":local,"offset":len(outgoing)}})
                    elif not params and scope == scopes[0] and pending:
                        result.update(pending.pop(0))
                        if "chunk" in result:
                            outgoing = file_bytes[1048576:]
                    if "chunk" not in params:
                        self.assertEqual(req["length"],0)
                    reply = {"id":req["id"],"ok":True,"result":result,"length":len(outgoing)}
                    bridge.write(json.dumps(reply).encode()+b"\n"+outgoing)
                done.set()

            pool = concurrent.futures.ThreadPoolExecutor(1)
            worker = pool.submit(respond)
            try:
                for _ in range(100):
                    reply = first.rpc("clipboard.subscribe")
                    if "result" in reply:
                        break
                    time.sleep(.01)
                token = reply["result"]["session"]
                uuid.UUID(token)
                other = second.rpc("clipboard.subscribe")["result"]["session"]
                self.assertNotEqual(token, other)
                self.assertNotEqual(scopes[0], scopes[1])
                self.assertIn("error", first.rpc("clipboard.sync", chunk={"id":remote}))
                self.assertIn("error", first.rpc("clipboard.sync", scope="peer"))
                offer = dict(kind="text",id=remote,size=len(text.encode()),text=text)
                self.assertEqual(first.rpc("clipboard.sync",offer=offer)["result"]["applied"],remote)
                pending.append({"offer":dict(id=local,kind="text",size=len(text.encode()),
                                             inline=base64.b64encode(text.encode()).decode())})
                self.assertEqual(first.message()["params"]["offer"],
                                 dict(id=local,kind="text",size=len(text.encode()),text=text))
                source[local] = photo
                pending.append({"offer":dict(id=local,kind="png",size=len(photo))})
                msg = first.message()
                self.assertEqual(msg["method"],"clipboard.changed")
                self.assertEqual(msg["params"],{"ok":True,"offer":dict(id=local,kind="png",size=len(photo))})
                self.state(("paired","stranger"))
                self.assertEqual(self.connect("stranger").bulk(token,local)[0],403)
                self.assertEqual(self.connect().bulk(other,local)[0],403)
                self.assertEqual(self.connect().bulk(token,local),(200,photo))
                self.assertEqual(self.connect().bulk(token,local)[0],403)
                self.assertTrue(first.rpc("clipboard.sync",applied=local)["result"]["ok"])
                offer = dict(kind="png",id=remote,size=len(photo))
                for bad in (dict(offer,inline="AA=="),dict(offer,size=33554433),dict(offer,id="bad")):
                    self.assertIn("error",first.rpc("clipboard.sync",offer=bad))
                self.assertEqual(first.rpc("clipboard.sync",offer=offer)["result"]["pull"],remote)
                self.assertEqual(self.connect().bulk(token,remote,b"x")[0],403)
                for width, height in ((16385,1),(8192,8192)):
                    bad = photo[:16] + width.to_bytes(4,"big") + height.to_bytes(4,"big")
                    item = str(uuid.uuid4())
                    invalid = dict(offer,id=item,size=len(bad))
                    self.assertEqual(first.rpc("clipboard.sync",offer=invalid)["result"]["pull"],item)
                    status, body = self.connect().bulk(token,item,bad)
                    self.assertEqual((status,json.loads(body)),(200,{"ok":False}))
                self.assertEqual(first.rpc("clipboard.sync",offer=offer)["result"]["pull"],remote)
                with concurrent.futures.ThreadPoolExecutor(1) as uploader:
                    future = uploader.submit(self.connect().bulk,token,remote,photo)
                    try:
                        self.assertTrue(decoding.wait(4))
                        time.sleep(.35)  # both subscriptions have had time to poll
                        for conn in (first, second):
                            self.assertIn("result",conn.rpc("ping"))
                    finally:
                        resume.set()
                    status, body = future.result(timeout=5)
                self.assertEqual((status,json.loads(body)),(200,{"ok":True,"applied":remote}))
                self.assertEqual(received,[photo])
                files = dict(kind="files",id=str(uuid.uuid4()),size=len(file_bytes),entries=manifest)
                self.assertEqual(first.rpc("clipboard.sync",offer=files)["result"]["offered"],files["id"])
                denied = self.connect()
                denied.bulk(token,files["id"],b"",length=len(file_bytes))
                self.assertEqual(denied.headers()[0],403)
                pending.append({"pull":files["id"]})
                self.assertEqual(first.message()["params"]["pull"],files["id"])
                status, body = self.connect().bulk(token,files["id"],file_bytes)
                self.assertEqual((status,json.loads(body)),(200,{"ok":True,"applied":files["id"]}))
                self.assertEqual(b"".join(received[1:]),file_bytes)
                local = str(uuid.uuid4())
                source[local] = file_bytes
                pending.append({"offer":dict(files,id=local)})
                self.assertEqual(first.message()["params"]["offer"],dict(files,id=local))
                self.assertEqual(self.connect().bulk(token,local),(200,file_bytes))
                self.assertTrue(first.rpc("clipboard.sync",applied=local)["result"]["ok"])
                self.assertEqual(first.rpc("clipboard.sync",offer=offer)["result"]["pull"],remote)
                slow = self.connect()
                slow.bulk(token,remote,b"x",length=len(photo))
                time.sleep(.1)
                self.assertIn("result",first.rpc("ping"))
                self.assertTrue(first.rpc("clipboard.sync",stop=True)["result"]["ok"])
                self.assertEqual(slow.reader.read(1),b"")
                self.assertEqual(self.connect().bulk(token,local)[0],403)
                self.control("expire")
                self.assertTrue(done.wait(4))
                self.assertCountEqual(scopes,closed)
            finally:
                first.close()
                second.close()
                pool.shutdown(wait=False)
                if worker.done():
                    worker.result()
        self.control("grant")
        self.control("session-locked")
        self.assertEqual(self.connect().rpc("clipboard.subscribe")["error"]["code"], -32000)

    def test_lock_cancels_bulk(self):
        conn = self.connect()
        item = str(uuid.uuid4())
        with open_pipe(self.pipe) as bridge:
            def respond():
                try:
                    while True:
                        line = bridge.readline()
                        if not line:
                            return
                        req = json.loads(line)
                        result = {"ok":True}
                        if "offer" in req.get("params",{}):
                            result["pull"] = item
                        self.assertNotIn("chunk",req.get("params",{}))
                        bridge.write(json.dumps({"ok":True,"id":req["id"],"length":0,
                                                 "result":result}).encode()+b"\n")
                except OSError:
                    pass  # locking disconnects the local bridge

            with concurrent.futures.ThreadPoolExecutor(1) as pool:
                worker = pool.submit(respond)
                try:
                    for _ in range(100):
                        reply = conn.rpc("clipboard.subscribe")
                        if "result" in reply:
                            break
                        time.sleep(.01)
                    token = reply["result"]["session"]
                    offer = dict(kind="png",id=item,size=33554432)
                    self.assertEqual(conn.rpc("clipboard.sync",offer=offer)["result"]["pull"],item)
                    slow = self.connect()
                    slow.bulk(token,item,b"x",length=offer["size"])
                    time.sleep(.1)
                    self.control("session-locked")
                    self.assertEqual(conn.message()["params"],{"ok":False,"cancel":True})
                    self.assertEqual(slow.reader.read(1),b"")
                    self.assertIn("result",conn.rpc("ping"))
                    self.assertEqual(self.connect().bulk(token,item)[0],403)
                finally:
                    self.control("session-locked")
                    worker.result(timeout=4)

    def test_clipboard_locked_during_read(self):
        conn = self.connect()
        with open_pipe(self.pipe) as bridge, concurrent.futures.ThreadPoolExecutor(1) as pool:
            def respond():
                request = json.loads(bridge.readline())
                self.assertEqual(request["method"], "clipboard.get")
                self.control("session-locked")
                reply = {"id": request["id"], "ok": True, "text": "fixture-only"}
                bridge.write(json.dumps(reply).encode() + b"\n")
            worker = pool.submit(respond)
            deadline = time.monotonic() + 4
            while True:
                reply = conn.rpc("clipboard.get")
                if reply.get("error", {}).get("message") != "desktop clipboard bridge unavailable":
                    break
                if time.monotonic() >= deadline:
                    self.fail("clipboard fixture did not connect")
                time.sleep(.01)
            worker.result(timeout=3)
            self.assertEqual(reply, {"id": 1, "jsonrpc": "2.0",
                                     "error": {"code": -32000, "message": "clipboard unavailable while screen is locked"}})

    def test_pipe_timeout(self):
        conn = self.connect()
        end = time.monotonic() + 4
        while True:
            try:
                bridge = open_pipe(self.pipe)
                break
            except OSError:
                if time.monotonic() >= end:
                    raise
                time.sleep(.02)
        with bridge:
            time.sleep(.15)
            start = time.monotonic()
            self.assertEqual(conn.rpc("clipboard.get")["error"]["message"], "desktop clipboard bridge unavailable")
            self.assertGreaterEqual(time.monotonic() - start, 2.8)
            self.assertLess(time.monotonic() - start, 4.5)

    def test_anonymous_pipe(self):
        conn = self.connect()
        with open_pipe(self.pipe, identification=0) as anonymous:
            kernel = ctypes.WinDLL("kernel32", use_last_error=True)
            handle = wintypes.HANDLE(msvcrt.get_osfhandle(anonymous.fileno()))
            count = wintypes.DWORD()
            self.assertFalse(kernel.ReadFile(handle, ctypes.create_string_buffer(1), 1, ctypes.byref(count), None))
            self.assertIn(ctypes.get_last_error(), (109, 232, 233))  # broken, closing, or disconnected
            self.assertEqual(conn.rpc("clipboard.get")["error"]["message"], "desktop clipboard bridge unavailable")

    def test_wrong_session(self):
        server = subprocess.Popen([EXE, str(self.root), "wrong-session"], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True)
        self.addCleanup(self.stop_server, server)
        conn = self.connect(port=int(server.stdout.readline()))
        pipe = rf"\\.\pipe\AuroraHostCompanion.Clipboard.v1.Test.{server.pid}"
        with open_pipe(pipe):
            self.assertEqual(conn.rpc("clipboard.get")["error"]["message"], "desktop clipboard bridge unavailable")
            self.assertEqual(conn.rpc("clipboard.subscribe")["error"]["message"], "desktop clipboard bridge unavailable")


if __name__ == "__main__":
    unittest.main(verbosity=2)
