#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the packaged streamer's pinned HTTPS access and control on loopback."""

import argparse
import base64
from contextlib import ExitStack
import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import os
from pathlib import Path
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import zlib
from threading import Thread
from urllib.parse import urlsplit


HOST_ID = "a2519288-e7d1-44b0-b172-79128ba6229a"
OTHER_ID = "6919e7e7-2428-44b8-a06d-a244c4877850"
AUTHORIZED = b"aurora-route-access/1,authorized"
NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
APPEARANCE_PNG = base64.b64decode(
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAC0lEQVQIHWP4DwQACfsD/cfOrC8AAAAASUVORK5CYII="
)


def make_certificate(openssl, directory, name):
    cert = directory / f"{name}.crt"
    key = directory / f"{name}.key"
    config = directory / "openssl.cnf"
    config.write_text("[req]\ndistinguished_name=dn\n[dn]\n", encoding="ascii")
    subprocess.run(
        [openssl, "genrsa", "-traditional", "-out", str(key), "2048"],
        check=True, capture_output=True, creationflags=NO_WINDOW,
    )
    subprocess.run(
        [openssl, "req", "-new", "-x509", "-config", str(config), "-key", str(key), "-out", str(cert),
         "-days", "1", "-subj", f"/CN={name}"],
        check=True, capture_output=True, creationflags=NO_WINDOW,
    )
    return cert, key


class GameStreamFixture(BaseHTTPRequestHandler):
    def peer_certificate(self):
        if isinstance(self.connection, ssl.SSLSocket):
            return self.connection.getpeercert(binary_form=True)
        return None

    def respond(self, status, content_type, payload):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        path = self.path.partition("?")[0]
        self.server.received.append((path, self.peer_certificate()))
        if path == "/aurora-privacy-appearance":
            if self.server.client_allowed:
                self.respond(200, "image/png", APPEARANCE_PNG)
            else:
                self.respond(401, "text/plain", b"unauthorized")
            return
        if self.server.client_allowed:
            xml = (f'<root status_code="200"><uniqueid>{self.server.host_id}</uniqueid>'
                   "<PairStatus>1</PairStatus></root>")
        else:
            xml = '<root status_code="401" status_message="Client not authorized" />'
        self.respond(200, "application/xml", xml.encode("ascii"))

    def do_POST(self):
        url = urlsplit(self.path)
        self.server.posts.append((url.path, url.query, self.peer_certificate()))
        if url.path == "/aurora-privacy-appearance" and self.server.client_allowed:
            body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
            digest = self.headers.get("X-Aurora-Privacy-Sha256")
            self.server.styles.append((url.query, body, digest, self.headers.get_content_type()))
            status = self.server.style_status.pop(0)
            if url.query == "action=save" and digest != hashlib.sha256(body).hexdigest():
                status = 422
            self.respond(status, "text/plain", b"")
        elif url.path == "/aurora-session-privacy" and self.server.client_allowed:
            if not self.server.privacy_available:
                self.respond(404, "text/html", b"<html><body>Not found</body></html>")
            elif url.query == "action=status":
                self.respond(200, "text/plain", self.server.privacy_state)
            else:
                self.respond(400, "text/plain", b"unsupported fixture action")
        elif url.path == "/aurora-video-bitrate-v2" and self.server.client_allowed and url.query == "action=status":
            self.respond(200, "text/plain", b"status " + b"a" * 32 + b" 20000 16000 25000 7")
        elif url.path in ("/aurora-session-displays", "/aurora-session-displays-v2") and self.server.client_allowed:
            if url.path.endswith("-v2") and not self.server.display_v2:
                self.respond(404, "text/html", b"<html><body>Not found</body></html>")
            else:
                self.respond(self.server.display_status, "application/json", self.server.display_body)
        elif url.path == "/aurora-session-safety" and self.server.client_allowed:
            session = "session=" + "a" * 32 + "&action="
            if url.query == session + "status":
                self.respond(200, "text/plain", self.server.safety_state)
                return
            prefix = session + "gain-"
            action = url.query.removeprefix(prefix)
            if not url.query.startswith(prefix) or not self.server.gain_supported:
                self.respond(400, "text/plain", b"failed")
                return
            if action != "status":
                if not action.isdecimal() or len(action) > 3 or int(action) > 100 or str(int(action)) != action:
                    self.respond(400, "text/plain", b"failed")
                    return
                self.server.capture_gain = int(action)
            self.respond(200, "text/plain", f"gain {self.server.capture_gain}".encode("ascii"))
        else:
            self.respond(401, "text/plain", b"unauthorized")

    def log_message(self, *_):
        pass


class LoopbackServer(HTTPServer):
    allow_reuse_address = False


class LoopbackIpv6Server(LoopbackServer):
    address_family = socket.AF_INET6


def bind_gamestream_ports(stack, address):
    server_type = LoopbackIpv6Server if address == "::1" else LoopbackServer
    for _ in range(16):
        with ExitStack() as attempt:
            base = attempt.enter_context(server_type((address, 0), GameStreamFixture))
            https_port = base.server_port - 5
            try:
                tls = attempt.enter_context(server_type((address, https_port), GameStreamFixture))
            except OSError:
                continue
            stack.enter_context(attempt.pop_all())
            return base, tls
    raise RuntimeError("Could not reserve temporary GameStream ports on loopback.")


def run_server(stack, server):
    server.received = []
    server.posts = []
    server.host_id = HOST_ID
    server.client_allowed = True
    server.privacy_available = True
    server.privacy_state = b"off"
    server.safety_state = b"ok 0 1 0 1 1 1"
    thread = Thread(target=server.serve_forever, daemon=True)
    thread.start()
    stack.callback(thread.join)
    stack.callback(server.shutdown)


def run_access(streamer, directory, endpoint, fingerprint, expected_id=HOST_ID, action="access", command="route-probe",
               extra_arguments=(), binary_appearance=False):
    environment = dict(os.environ)
    for name in (
        "AURORA_GAMESTREAM_HOST_UUID",
        "AURORA_GAMESTREAM_RELAY_BASE",
        "AURORA_GAMESTREAM_PAIRED_HOST_UUID",
    ):
        environment.pop(name, None)
    environment.pop("AURORA_PRIVACY_APPEARANCE_BINARY", None)
    if binary_appearance:
        environment["AURORA_PRIVACY_APPEARANCE_BINARY"] = "1"
    environment["AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256"] = fingerprint
    arguments = [str(streamer), "--aurora-runtime", command, endpoint, expected_id]
    if command == "session-safety":
        arguments.append("a" * 32)
    return subprocess.run(
        [*arguments, action, *extra_arguments],
        cwd=directory, env=environment, timeout=12, capture_output=True, creationflags=NO_WINDOW,
    )


def check_client_proof(streamer, openssl, directory, host_der):
    host_fingerprint = hashlib.sha256(host_der).digest()
    # Reproducible, synthetic nonce and Tailscale scope.
    challenge = b"n" * 32 + host_fingerprint + b"s" * 32
    env = dict(os.environ)
    env["AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256"] = host_fingerprint.hex()
    env.pop("AURORA_GAMESTREAM_RELAY_BASE", None)
    env.pop("AURORA_GAMESTREAM_HOST_UUID", None)

    def collect(encoded_challenge, environment):
        return subprocess.run(
            [str(streamer), "--aurora-runtime", "client-proof", encoded_challenge],
            cwd=directory, env=environment, timeout=12, capture_output=True, creationflags=NO_WINDOW,
        )

    response = collect(challenge.hex(), env)
    assert response.returncode == 0, response.stderr
    version, encoded_certificate, encoded_signature = response.stdout.strip().split(b",")
    assert version == b"aurora-client-proof/1"
    client_der = base64.b64decode(encoded_certificate, validate=True)
    client_certificate = directory / "client.crt"
    client_certificate.write_text(ssl.DER_cert_to_PEM_cert(client_der), encoding="ascii")
    signature = directory / "signature.bin"
    signature.write_bytes(base64.b64decode(encoded_signature, validate=True))
    public_key = directory / "client.pub"
    subprocess.run(
        [openssl, "x509", "-in", str(client_certificate), "-pubkey", "-noout", "-out", str(public_key)],
        check=True, capture_output=True, creationflags=NO_WINDOW,
    )

    def verify(transcript_challenge):
        transcript = directory / "transcript.bin"
        transcript.write_bytes(
            b"aurora-client-proof/1\0" + transcript_challenge + hashlib.sha256(client_der).digest()
        )
        return subprocess.run(
            [openssl, "dgst", "-sha256", "-verify", str(public_key), "-signature", str(signature), str(transcript)],
            capture_output=True, creationflags=NO_WINDOW,
        ).returncode

    assert verify(challenge) == 0
    assert verify(b"x" + challenge[1:]) != 0
    assert verify(challenge[:32] + b"x" * 32 + challenge[64:]) != 0
    assert verify(challenge[:-1] + b"x") != 0
    for rejected in (
        collect(challenge.hex()[:-1], env),
        collect(challenge.hex(), {**env, "AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256": "0" * 64}),
        collect((bytes(32) + challenge[32:]).hex(), env),
    ):
        assert rejected.returncode != 0 and not rejected.stdout

    # A separate process must prove possession of the same key after a cold
    # controller restart. Keep the local identity but leave the host cache empty.
    next_challenge = b"r" * 32 + challenge[32:]
    restarted = collect(next_challenge.hex(), env)
    assert restarted.returncode == 0, restarted.stderr
    new_version, new_certificate, new_signature = restarted.stdout.strip().split(b",")
    assert new_version == version and base64.b64decode(new_certificate, validate=True) == client_der
    signature.write_bytes(base64.b64decode(new_signature, validate=True))
    assert verify(next_challenge) == 0 and verify(challenge) != 0
    print("Cold portable profile created one identity and a fresh process proved the same key.")
    return client_certificate, client_der


def check_session_controls(run, secure, host_fingerprint, client_der):
    replies = (
        ("privacy", "/aurora-session-privacy", b"off"),
        ("bitrate", "/aurora-video-bitrate-v2", b"status " + b"a" * 32 + b" 20000 16000 25000 7"),
        ("session-safety", "/aurora-session-safety", secure.safety_state),
    )
    for command, path, payload in replies:
        secure.received.clear()
        secure.posts.clear()

        confirmed = run(host_fingerprint, command=command, action="status")
        assert confirmed.returncode == 0 and confirmed.stdout.strip() == payload, confirmed
        assert secure.received == [("/serverinfo", client_der)]
        query = "session=" + "a" * 32 + "&action=status" if command == "session-safety" else "action=status"
        assert secure.posts == [(path, query, client_der)]
        secure.received.clear()
        secure.posts.clear()

        for invalid_pin in ("0" * 64, ""):
            refused = run(invalid_pin, command=command, action="status")
            assert refused.returncode != 0 and not refused.stdout.strip(), refused
        assert not secure.received and not secure.posts, "A control command must verify the pin before HTTP."

        wrong_host = run(host_fingerprint, OTHER_ID, command=command, action="status")
        assert wrong_host.returncode != 0 and not wrong_host.stdout.strip() and not secure.posts, wrong_host
        secure.client_allowed = False
        denied = run(host_fingerprint, command=command, action="status")
        assert denied.returncode != 0 and not denied.stdout.strip() and not secure.posts, denied
        secure.client_allowed = True

    secure.safety_state = b"ok 0 1 0 1 2 1"
    invalid = run(host_fingerprint, command="session-safety", action="status")
    assert invalid.returncode != 0 and not invalid.stdout, invalid
    secure.posts.clear()
    secure.privacy_state = b"unavailable"
    unconfirmed = run(host_fingerprint, command="privacy", action="status")
    assert unconfirmed.returncode == 0 and unconfirmed.stdout.strip() == b"unavailable", unconfirmed
    secure.privacy_available = False
    missing = run(host_fingerprint, command="privacy", action="status")
    assert missing.returncode == 0 and missing.stdout.strip() == b"unsupported", missing
    rejected = run(host_fingerprint, command="privacy", action="on")
    assert rejected.returncode != 0 and not rejected.stdout.strip(), rejected
    assert secure.posts == [("/aurora-session-privacy", query, client_der)
                            for query in ("action=status", "action=status", "action=on")], secure.posts


def check_privacy_appearance(run, secure, pin, client_der):
    secure.received.clear()
    for binary in (False, True):
        reply = run(pin, command="privacy-appearance", action="read", binary_appearance=binary)
        assert reply.returncode == 0, reply
        if binary:
            assert reply.stdout == b"png\n" + APPEARANCE_PNG, reply
        else:
            assert reply.stdout.strip() == b"image=" + base64.b64encode(APPEARANCE_PNG), reply
    assert secure.received == [
        (path, client_der) for _ in range(2) for path in ("/serverinfo", "/aurora-privacy-appearance")
    ], secure.received
    refused = run("0" * 64, command="privacy-appearance", action="read", binary_appearance=True)
    assert refused.returncode != 0 and not refused.stdout and len(secure.received) == 4, refused

    def save(value, *statuses, fingerprint=pin):
        secure.posts.clear()
        secure.styles = []
        secure.style_status = list(statuses)
        result = run(fingerprint, command="privacy-appearance", action="save", extra_arguments=(str(value),))
        assert not secure.style_status and len(secure.posts) == len(statuses), (result, secure.posts)
        assert all(path == "/aurora-privacy-appearance" and cert == client_der for path, _, cert in secure.posts)
        if statuses and statuses[-1] == 204:
            assert result.returncode == 0 and result.stdout.strip() == b"saved", result
        else:
            assert result.returncode != 0 and not result.stdout, result
        return secure.styles

    empty = (b"", None, "application/x-www-form-urlencoded")
    for number in range(1, 9):
        assert save(f"aurora-preset:{number}", 204) == [(f"action=preset&id={number}", *empty)]
    for suffix in ("0", "9", "01", "+1", "1&action=save", "1%26id=2", "1#x", "1\n"):
        save("aurora-preset:" + suffix)
    save("aurora-preset:1", fingerprint="0" * 64)
    save("aurora-preset:2", 409)

    # Use a unique, valid PNG with a distinctive compression level to detect re-encoding.
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    pixels = b"".join(b"\0" + os.urandom(16 * 3) for _ in range(9))
    png = (APPEARANCE_PNG[:8] + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 9, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(pixels, 0)) + chunk(b"IEND", b""))
    digest = hashlib.sha256(png).hexdigest()
    if os.name == "nt":
        root = Path(os.environ["LOCALAPPDATA"])
    elif sys.platform == "darwin":
        root = Path.home() / "Library/Application Support"
    else:
        root = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share"))
    file = root / "Aurora" / "PrivacyLibrary" / f"aurora-{digest}.png"
    file.parent.mkdir(parents=True, exist_ok=True)
    upload = ("action=save", png, digest, "image/png")
    cached = (f"action=cached&sha256={digest}", *empty)
    with file.open("xb") as output:
        output.write(png)
    try:
        assert save(file, 422) == [upload]
        assert save(file, 204) == [upload]
        assert save(file, 204) == [cached]
        assert save(file, 403) == [cached]
        assert save(file, 409, 204) == [cached, upload]
        assert save(file, 409, 422) == [cached, upload]
        assert save(file, 204) == [upload]
        file.write_bytes(png + b"x")
        save(file)
    finally:
        file.unlink()


def check_capture_gain(run, secure, pin, client_der):
    secure.received.clear()
    secure.posts.clear()
    secure.capture_gain = 100
    secure.gain_supported = True
    for action, confirmed in (("gain-status", 100), ("gain-32", 32), ("gain-status", 32), ("gain-0", 0)):
        reply = run(pin, command="session-safety", action=action)
        assert reply.returncode == 0 and reply.stdout.strip() == f"gain {confirmed}".encode("ascii"), reply
        assert secure.posts[-1] == ("/aurora-session-safety", f"session={'a' * 32}&action={action}", client_der)

    post_count = len(secure.posts)
    for invalid in ("gain-101", "gain--1", "gain-00"):
        reply = run(pin, command="session-safety", action=invalid)
        assert reply.returncode != 0 and not reply.stdout.strip(), reply
    wrong_pin = run("0" * 64, command="session-safety", action="gain-80")
    assert wrong_pin.returncode != 0 and len(secure.posts) == post_count
    secure.gain_supported = False
    old_host = run(pin, command="session-safety", action="gain-status")
    assert old_host.returncode != 0 and not old_host.stdout.strip(), old_host


def check_display_controls(run, secure, pin, client_der):
    secure.display_v2 = True
    secure.posts.clear()

    def create(fingerprint=pin):
        return run(fingerprint, command="display-control", action="create", extra_arguments=("57",))

    for status, payload in ((200, b'{"status":"ok","displayId":20}'),
                            (409, b'{"status":"capacity"}'), (503, b'{"status":"unavailable"}')):
        secure.display_status, secure.display_body = status, payload
        reply = create()
        assert reply.returncode == 0 and reply.stdout.strip() == payload, reply
        assert secure.posts.pop() == ("/aurora-session-displays-v2", "operation=create&request=57", client_der)
        assert not secure.posts

    secure.display_v2 = False
    secure.display_status, secure.display_body = 200, b'{"status":"ok","displayId":20}'
    legacy = create()
    assert legacy.returncode == 0 and legacy.stdout.strip() == secure.display_body, legacy
    assert secure.posts == [
        ("/aurora-session-displays-v2", "operation=create&request=57", client_der),
        ("/aurora-session-displays", "operation=create", client_der),
    ]
    secure.posts.clear()
    refused = create("0" * 64)
    assert refused.returncode != 0 and not secure.posts, refused


def check_access_and_route_probe(streamer, directory, host_fingerprint, client_der, context, address, check_controls,
                                 check_gain, check_displays):
    with ExitStack() as stack:
        plain, secure = bind_gamestream_ports(stack, address)
        secure.socket = context.wrap_socket(secure.socket, server_side=True)
        run_server(stack, secure)
        run_server(stack, plain)
        endpoint = f"[{address}]:{plain.server_port}" if address == "::1" else f"{address}:{plain.server_port}"

        trusted = run_access(streamer, directory, endpoint, host_fingerprint)
        assert trusted.returncode == 0 and trusted.stdout.strip() == AUTHORIZED, trusted
        assert secure.received == [("/serverinfo", client_der)], secure.received

        incorrect_pin = run_access(streamer, directory, endpoint, "0" * 64)
        assert incorrect_pin.returncode != 0 and not incorrect_pin.stdout.strip(), incorrect_pin
        missing_pin = run_access(streamer, directory, endpoint, "")
        assert missing_pin.returncode != 0 and not missing_pin.stdout.strip(), missing_pin
        assert len(secure.received) == 1, "The incorrect pin must stop before sending an HTTPS request."

        other_host = run_access(streamer, directory, endpoint, host_fingerprint, OTHER_ID)
        assert other_host.returncode != 0 and not other_host.stdout.strip(), other_host
        assert len(secure.received) == 2

        secure.client_allowed = False
        denied = run_access(streamer, directory, endpoint, host_fingerprint)
        assert denied.returncode != 0 and not denied.stdout.strip(), denied
        assert len(secure.received) == 3

        secure.client_allowed = True
        quality = run_access(streamer, directory, endpoint, host_fingerprint, action="sample")
        assert quality.returncode == 0 and quality.stdout.startswith(b"aurora-route/1,3,"), quality
        assert secure.received == [("/serverinfo", client_der)] * 6, secure.received
        print(f"{address}: pinned HTTPS, rejected pin/UUID/client, and three route samples passed.")
        if check_controls or check_gain or check_displays:
            def invoke(pin, expected_id=HOST_ID, **operation):
                return run_access(streamer, directory, endpoint, pin, expected_id, **operation)

        if check_controls:
            check_session_controls(invoke, secure, host_fingerprint, client_der)
            check_privacy_appearance(invoke, secure, host_fingerprint, client_der)
            print(f"{address}: pinned privacy, bitrate, safety and binary/legacy PNG controls passed without a cached host certificate.")
        if check_gain:
            check_capture_gain(invoke, secure, host_fingerprint, client_der)
            print(f"{address}: paired capture gain read, set, validation and legacy compatibility passed.")
        if check_displays:
            check_display_controls(invoke, secure, host_fingerprint, client_der)
            print(f"{address}: display create request ID, typed rejection, and pinned legacy fallback passed.")
        assert not plain.received and not plain.posts, "Aurora must never fall back to the plaintext port."


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("streamer", type=Path)
    parser.add_argument("--openssl", default="openssl")
    parser.add_argument("--check-session-controls", action="store_true")
    parser.add_argument("--check-capture-gain", action="store_true")
    parser.add_argument("--check-display-controls", action="store_true")
    args = parser.parse_args()
    streamer = args.streamer.resolve(strict=True)

    with tempfile.TemporaryDirectory(prefix="aurora-stream-access-") as temp:
        directory = Path(temp)
        (directory / "portable.dat").touch()
        host_certificate, host_key = make_certificate(args.openssl, directory, "localhost")
        host_der = ssl.PEM_cert_to_DER_cert(host_certificate.read_text(encoding="ascii"))
        host_fingerprint = hashlib.sha256(host_der).hexdigest()
        client_certificate, client_der = check_client_proof(streamer, args.openssl, directory, host_der)

        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(host_certificate, host_key)
        context.load_verify_locations(cafile=str(client_certificate))
        context.verify_mode = ssl.CERT_REQUIRED
        check_access_and_route_probe(streamer, directory, host_fingerprint, client_der, context, "127.0.0.1",
                                     args.check_session_controls, args.check_capture_gain, args.check_display_controls)
        if socket.has_ipv6:
            check_access_and_route_probe(streamer, directory, host_fingerprint, client_der, context, "::1",
                                         args.check_session_controls, args.check_capture_gain, args.check_display_controls)
        else:
            print("IPv6 route probe skipped because the test system has no IPv6 support.")


if __name__ == "__main__":
    main()
