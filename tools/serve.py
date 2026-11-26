#!/usr/bin/env python3
"""Serves a folder on localhost with caching off, so that a reload always
loads the newest build (python's plain http.server lets the browser keep an
old index.wasm).

usage: serve.py <folder> <port>
"""
import functools
import http.server
import sys
from pathlib import Path


class Handler(http.server.SimpleHTTPRequestHandler):
    def send_head(self):
        root = Path(self.directory).resolve()
        path = Path(self.translate_path(self.path))
        try:
            allowed = path.resolve().is_relative_to(root)
            if allowed and path.is_dir():
                for name in ("index.html", "index.htm"):
                    index = path / name
                    if index.is_file():
                        allowed = index.resolve().is_relative_to(root)
                        break
        except (OSError, RuntimeError, ValueError):
            allowed = False
        if not allowed:
            self.send_error(404, "File not found")
            return None
        return super().send_head()

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


try:
    folder, port = sys.argv[1:]
    server = http.server.ThreadingHTTPServer(("127.0.0.1", int(port)), functools.partial(Handler, directory=folder))
except (ValueError, OverflowError):
    sys.exit("usage: serve.py <folder> <port>")
except OSError as error:
    sys.exit(f"Cannot serve {folder} on localhost:{port}: {error.strerror}")

with server:
    print(f"Serving http://localhost:{server.server_port}/  (Ctrl-C to stop)", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
