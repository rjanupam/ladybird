#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import http.server
import json
import subprocess
import sys
import tempfile
import threading
from pathlib import Path


class Handler(http.server.BaseHTTPRequestHandler):
    # Shows what the site stored before, then stores the value of the query, if there is one.
    PAGE = b"""<!DOCTYPE html><body><script>
        document.body.textContent = "stored: " + localStorage.getItem("value");
        if (location.search)
            localStorage.setItem("value", location.search.slice(1));
    </script>"""

    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(self.PAGE)))
        self.end_headers()
        self.wfile.write(self.PAGE)

    def log_message(self, *arguments):
        pass


def main():
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_port}/"

    with tempfile.TemporaryDirectory() as directory:
        profile = Path(directory) / "profile"

        def stored(container, value=None):
            arguments = ["--container", container] if container else []
            return subprocess.check_output(
                [sys.argv[1], "--profile-path", profile, "--headless=text", *arguments, f"{url}?{value}" if value else url],
                timeout=30,
                text=True,
            ).strip()

        # Each container, and the browser outside of any, starts out with nothing of the others.
        assert stored("Work", "work") == "stored: null"
        assert stored("Home", "home") == "stored: null"
        assert stored(None, "outside") == "stored: null"

        # Each keeps its own from one run to the next, and the name of a container finds it again.
        assert stored("Work") == "stored: work"
        assert stored("Home") == "stored: home"
        assert stored(None) == "stored: outside"

        registry = json.loads(next(profile.rglob("Containers.json")).read_text())
        assert [container["name"] for container in registry["containers"]] == ["Work", "Home"], registry


if __name__ == "__main__":
    main()
