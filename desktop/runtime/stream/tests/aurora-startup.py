# SPDX-License-Identifier: GPL-3.0-only
"""Windows: python -B tests/aurora-startup.py <absolute path to AuroraStream.exe>"""
import ctypes
from ctypes.wintypes import MSG
from concurrent.futures import ThreadPoolExecutor
import time
from contextlib import ExitStack
from hashlib import sha256
import os
from pathlib import Path
import runpy
import ssl
import subprocess
import sys
import tempfile
import uuid
from urllib.parse import parse_qs, urlsplit

root = Path(__file__).resolve().parents[4]
fixture = runpy.run_path(str(root / "tests/runtime-entry/Test-PinnedStreamerAccess.py"))
streamer = Path(sys.argv[1]).resolve(strict=True)
host = fixture["HOST_ID"]
other = fixture["OTHER_ID"]


def invitation(stack):
    user, kernel = ctypes.windll.user32, ctypes.windll.kernel32
    token = uuid.uuid4().hex
    name = "Aurora.Embedded." + token
    user.CreateWindowExW.restype = kernel.CreateEventW.restype = ctypes.c_void_p
    parent = 0
    for style in (0, 0x40000000):
        parent = user.CreateWindowExW(0, "STATIC", "", style, 0, 0, 640, 480,
                                      ctypes.c_void_p(parent), None, None, None)
        assert parent
        stack.callback(user.DestroyWindow, ctypes.c_void_p(parent))
    assert user.SetPropW(ctypes.c_void_p(parent), name, 1)
    for suffix in (".ready", ".stop", ".fullscreen"):
        event = kernel.CreateEventW(None, True, False, "Local\\" + name + suffix)
        assert event
        stack.callback(kernel.CloseHandle, ctypes.c_void_p(event))
    return f"{parent}:{os.getpid()}:{token}"


class Startup(fixture["GameStreamFixture"]):
    def do_GET(self):
        path = self.path.partition("?")[0]
        self.server.received.append((path, self.peer_certificate()))
        if path == "/serverinfo" and self.server.replies:
            self.respond(200, "application/xml", self.server.replies.pop(0).encode("ascii"))
        elif path in ("/launch", "/resume"):
            query = parse_qs(urlsplit(self.path).query)
            self.server.launch = (query.get("appid"), query.get("auroraBatch"))
            self.respond(200, "application/xml", b'<root status_code="503" status_message="test stop"/>')
        else:
            # Stop before launch. Reaching applist proves the verified host was accepted.
            self.respond(200, "application/xml", b'<root status_code="200"/>')


with ExitStack() as stack:
    work = root / "desktop/obj/windows/online-stream"
    work.mkdir(exist_ok=True, parents=True)
    directory = Path(stack.enter_context(tempfile.TemporaryDirectory(dir=work)))
    (directory / "portable.dat").touch()
    cert, key = fixture["make_certificate"]("openssl", directory, "localhost")
    der = ssl.PEM_cert_to_DER_cert(cert.read_text(encoding="ascii"))
    pin = sha256(der).hexdigest()
    client, client_der = fixture["check_client_proof"](streamer, "openssl", directory, der)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    context.load_verify_locations(cafile=str(client))
    context.verify_mode = ssl.CERT_REQUIRED
    plain, tls = fixture["bind_gamestream_ports"](stack, "127.0.0.1")
    tls.socket = context.wrap_socket(tls.socket, server_side=True)
    for server in (plain, tls):
        server.RequestHandlerClass = Startup
        server.replies = []
        fixture["run_server"](stack, server)
    embedded = invitation(stack)
    workers = stack.enter_context(ThreadPoolExecutor(1))
    endpoint = f"127.0.0.1:{plain.server_port}"

    def check(label, replies, code, fingerprint=pin, accepted=False, launch=None, batch=False):
        env = {k: v for k, v in os.environ.items() if not k.startswith("AURORA_")}
        env.update(AURORA_EMBEDDED_SESSION=embedded, AURORA_GAMESTREAM_PAIRED_HOST_UUID=host,
                   AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256=fingerprint)
        tls.launch = None
        if launch == "/resume":
            env["AURORA_STREAM_RESUME_ONLY"] = "1"
        tls.received.clear()
        tls.replies = list(replies)
        future = workers.submit(subprocess.run, [streamer, "--aurora-runtime", "stream", endpoint, "Desktop"],
                                cwd=directory, env=env, capture_output=True, timeout=15,
                                creationflags=fixture["NO_WINDOW"])
        # SDL sends synchronous Win32 messages to the embedding parent.
        msg = MSG()
        user = ctypes.windll.user32
        while not future.done():
            while user.PeekMessageW(ctypes.byref(msg), None, 0, 0, 1):
                user.TranslateMessage(ctypes.byref(msg))
                user.DispatchMessageW(ctypes.byref(msg))
            time.sleep(0.01)
        result = future.result()
        expected = [("/serverinfo", client_der)] * len(replies)
        if accepted:
            expected.append(("/applist", client_der))
        if launch:
            expected.append((launch, client_der))
        actual = [p for p, _ in tls.received]
        print(label, result.returncode, actual, flush=True)
        if launch:
            assert tls.launch == (["37"], ["1"] if batch else None), (tls.launch, result.stderr[-500:])
        assert not plain.received and not plain.posts and not tls.posts
        assert result.returncode == code and tls.received == expected, result.stderr[-500:]

    ready = f'<root status_code="200"><uniqueid>{host}</uniqueid><PairStatus>1</PairStatus></root>'
    expired = ready.replace(">1<", ">0<")
    probing = ready.replace("</root>", "<AuroraEncoderStatus>probing</AuroraEncoderStatus></root>")
    denied = ('<root status_code="401" query="/serverinfo" '
              'status_message="The client is not authorized. Certificate verification failed."/>')
    check("wrong pin", [], 1, "0" * 64)
    check("wrong UUID", [expired.replace(host, other)], 1)
    check("unbound denial", [denied], 1)
    check("unpaired", [expired], 45)
    check("UUID changed", [probing, expired.replace(host, other)], 1)
    check("revoked while probing", [probing, denied], 45)
    desktop = ready.replace("</root>", "<hostname>Fixture</hostname><appversion>7.1.431.-1</appversion>"
                            "<GfeVersion>3.23.0.74</GfeVersion><AuroraDesktopAppId>37</AuroraDesktopAppId></root>")
    batch = desktop.replace("</root>", "<AuroraRtspBatch>1</AuroraRtspBatch></root>")
    busy = batch.replace("</root>", "<state>SUNSHINE_SERVER_BUSY</state><currentgame>37</currentgame></root>")
    check("other app active", [busy.replace(">37</currentgame>", ">38</currentgame>")], 1)
    check("direct launch", [desktop], 1, launch="/launch")
    check("batch launch", [batch], 1, launch="/launch", batch=True)
    check("same app resume", [busy], 1, launch="/resume", batch=True)
    check("ready", [ready], 1, accepted=True)
    check("saved binding", [denied], 45)
    check("encoder ready", [probing, ready], 1, accepted=True)
