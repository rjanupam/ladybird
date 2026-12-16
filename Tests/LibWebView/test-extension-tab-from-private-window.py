#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

MANIFEST = {
    "manifest_version": 2,
    "name": "Opens a tab",
    "version": "1",
    "browser_specific_settings": {"gecko": {"id": "opens-a-tab@example.com"}},
    "permissions": ["tabs", "<all_urls>"],
    "background": {"scripts": ["background.js"]},
}

# The server answers the first request once the page of the private window has loaded.
BACKGROUND = """
fetch("URL/wait").then(() => browser.tabs.create({ url: "URL/opened" }))
    .then(tab => fetch("URL/created?" + tab.incognito));
"""


def main():
    private_page_loaded = threading.Event()
    opened = threading.Event()
    created = threading.Event()
    answers = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            path, _, query = self.path.partition("?")
            if path == "/private":
                private_page_loaded.set()
            elif path == "/wait":
                private_page_loaded.wait(30)
                # NB: The window is active by the time that its page loads, but the Hub may not have heard of it yet.
                time.sleep(1)
            elif path == "/opened":
                opened.set()
            elif path == "/created":
                answers.append(query)
                created.set()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "0")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()

        def log_message(self, *arguments):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_port}"

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as directory:
        extension = Path(directory) / "extension"
        extension.mkdir()
        (extension / "manifest.json").write_text(json.dumps(MANIFEST))
        (extension / "background.js").write_text(BACKGROUND.replace("URL", url))

        browser = subprocess.Popen(
            [
                sys.argv[1],
                "--profile-path",
                Path(directory) / "profile",
                "--load-extension",
                extension,
                "--new-window",
                "--private",
                f"{url}/private",
            ],
            env={**os.environ, "QT_QPA_PLATFORM": "offscreen"},
        )
        try:
            # The tab of an extension is never private, so it opens outside of the private window that is active.
            assert opened.wait(40), f"The tab did not open; the browser's exit code is {browser.poll()}"
            assert created.wait(10), f"tabs.create() did not resolve; the browser's exit code is {browser.poll()}"
            assert answers == ["false"], answers
            assert browser.poll() is None, browser.returncode
        finally:
            browser.terminate()
            browser.wait(20)


if __name__ == "__main__":
    main()
