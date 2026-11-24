#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Loopback-only synthetic TLS fixture. Certificates/keys are generated outside Git."""
import http.server
import pathlib
import ssl
import sys
import time

class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        try:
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
