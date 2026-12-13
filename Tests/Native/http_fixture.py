#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Loopback-only synthetic TLS fixture. Certificates/keys are generated outside Git."""
import http.server
import pathlib
import ssl
import sys
import time

# Box-art sources (src/metadata.rs thumbnail_mirror_fixture): "/server" is a
# working thumbnail server, "/empty" one whose index is empty and whose files 404,
# "/down" (and "/down/raw", "/down/api") is unreachable; "/mirror/raw" and
# "/mirror/api" are the GitHub mirror's files and git-trees listing.
ZELDA = "Legend of Zelda, The - The Minish Cap"
NAMES = [f"{ZELDA} (Europe) (En,Fr,De,Es,It)", f"{ZELDA} (USA)", f"{ZELDA} (Japan)"]
GBA = "Nintendo - Game Boy Advance"


def png():
    import struct
    import zlib
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    rows = b"".join(b"\x00" + b"\x40\x80\xc0\xff" * 4 for _ in range(3))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 3, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def box_art(path):
    """The body for a box-art source path, or None for a 404 (503 when down)."""
    from urllib.parse import quote, unquote
    import json
    path = unquote(path)
    if path.startswith("/down"):
        return 503
    if path == f"/server/{GBA}/Named_Boxarts/":
        return "".join(f'<a href="{quote(name)}.png">x</a>' for name in NAMES).encode()
    if path == f"/empty/{GBA}/Named_Boxarts/":
        return b"<html><title>Index of /</title><h1>Index of /</h1></html>"
    repo = GBA.replace(" ", "_")
    if path == f"/mirror/api/{repo}/git/trees/master:Named_Boxarts":
        return json.dumps({"tree": [{"path": f"{name}.png", "type": "blob"} for name in NAMES],
                           "truncated": False}).encode()
    for prefix in (f"/server/{GBA}/Named_Boxarts/", f"/mirror/raw/{repo}/master/Named_Boxarts/"):
        if path.startswith(prefix) and path[len(prefix):-4] in NAMES and path.endswith(".png"):
            return png()
    return None


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        try:
            if self.path.startswith(("/server/", "/empty/", "/down", "/mirror/")):
                body = box_art(self.path)
                if body is None or isinstance(body, int):
                    self.send_error(body or 404)
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            if self.path in ("/redirect", "/plain-redirect"):
                self.send_response(302)
                scheme = "https" if self.path == "/redirect" else "http"
                self.send_header("Location", f"{scheme}://127.0.0.1:{self.server.server_port}/ok")
                self.end_headers()
                return
            if self.path == "/missing":
                self.send_error(404)
                return
            body = b"synthetic download payload" if self.path == "/ok" else b""
            if self.path in ("/big", "/stream", "/slow"):
                body = b"x" * 65536
            self.send_response(200)
            if self.path != "/stream":
                self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            for offset in range(0, len(body), 256):
                self.wfile.write(body[offset:offset + 256])
                self.wfile.flush()
                if self.path == "/slow":
                    time.sleep(0.025)
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass

server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
server.daemon_threads = True
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(sys.argv[1], sys.argv[2])
server.socket = context.wrap_socket(server.socket, server_side=True)
pathlib.Path(sys.argv[3]).write_text(str(server.server_port))
server.serve_forever()
