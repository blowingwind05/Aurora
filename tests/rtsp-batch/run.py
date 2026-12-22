# SPDX-License-Identifier: GPL-3.0-only
"""Run against the linked Aurora common-c test client, on loopback only."""
import socket
import struct
import subprocess
import sys
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

cipher = AESGCM(bytes([0x17]) * 16)
commands = ['OPTIONS','DESCRIBE','SETUP','SETUP','SETUP','ANNOUNCE','PLAY']


def exact(conn, size):
    data = bytearray()
    while len(data) < size:
        chunk = conn.recv(size-len(data))
        if not chunk:
            raise EOFError("client closed before batch was complete")
        data.extend(chunk)
    return bytes(data)


def exchange(conn, index, scenario):
    length, seq = struct.unpack('!II', exact(conn, 8))
    assert 0x80000000 < length <= 0x80100000
    tag = exact(conn, 16)
    data = exact(conn, length & 0x7fffffff)
    request = cipher.decrypt(struct.pack('<I6x2s',seq,b'CR'), data + tag, None)
    assert request.startswith(commands[index].encode() + b' ') and b'auroraBatch' not in request
    assert f'CSeq: {index+1}\r\n'.encode() in request
    if 2 <= index <= 4:
        assert request.startswith(b'SETUP streamid=' + [b'audio', b'video', b'control'][index-2])
    if index >= 5:
        assert b'Session: fixture' in request
    body = (b'v=0\r\na=x-ss-general.encryptionSupported:7\r\na=x-ss-general.encryptionRequested:7\r\n'
            if index == 1 else b'')
    headers = (b'Session: fixture;timeout = 90\r\nTransport: server_port=49091\r\n'
               if 2 <= index <= 4 else b'')
    cseq = 99 if index == 1 and scenario == 'wrong-reply' else index+1
    response = (f'RTSP/1.0 200 OK\r\nCSeq: {cseq}\r\nContent-Length: {len(body)}\r\n'.encode() +
                headers + b'\r\n' + body)
    sealed = cipher.encrypt(struct.pack('<I6x2s',index+1,b'HR'), response, None)
    return struct.pack('!II',len(response)|0x80000000,index+1) + sealed[-16:] + sealed[:-16]


def run(client, scenario):
    legacy = scenario == 'legacy'
    with socket.socket() as server:
        server.bind(('127.0.0.1',0))
        server.settimeout(4)
        server.listen()
        url = 'rtspenc://127.0.0.1:' + str(server.getsockname()[1]) + ('' if legacy else '?auroraBatch=1')
        process = subprocess.Popen([client,url],stderr=subprocess.PIPE)
        try:
            for attempt in range(7 if legacy else 1):
                with server.accept()[0] as conn:
                    conn.settimeout(3)
                    # Do not return even the first response until every request in this flight arrives.
                    batches = [[attempt]] if legacy else [range(5),range(5,7)]
                    for batch in batches:
                        replies = b''.join(exchange(conn,i,scenario) for i in batch)
                        if scenario == 'short':
                            conn.sendall(replies[:15])
                            break
                        if scenario == 'corrupt':
                            conn.sendall(replies[:10] + bytes([replies[10]^1]) + replies[11:])
                            break
                        conn.sendall(replies[:3])
                        conn.sendall(replies[3:])
                        if scenario == 'wrong-reply':
                            break
            code = process.wait(timeout=4)
            assert code == (0 if scenario in ('legacy','batch') else 1), code
            print('PASS',scenario)
        except Exception:
            process.kill()
            print(process.communicate()[1].decode(errors='replace')[-1000:])
            raise
        finally:
            process.stderr.close()


if __name__ == '__main__':
    for scenario in ('batch', 'legacy', 'short', 'wrong-reply', 'corrupt'):
        run(sys.argv[1], scenario)
