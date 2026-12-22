#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import http.server
import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from contextlib import contextmanager
from pathlib import Path

# The extension calls what the server asks it to, and tells the server the result.
BACKGROUND = """
(async () => {
    for (;;) {
        const { path, args } = await (await fetch("URL/command")).json();
        const [namespace, name] = path.split(".");
        let answer;
        try {
            answer = { result: (await (browser[namespace] ?? window[namespace])[name](...args)) ?? null };
        } catch (error) {
            answer = { error: error.message };
        }
        await fetch("URL/answer", { method: "POST", body: JSON.stringify(answer) });
    }
})();
"""


@contextmanager
def run_browser(binary, containers, permissions=("tabs", "<all_urls>"), background=""):
    """Runs the browser with the containers and an extension, and gives its URL, on two sites, and a way to call the
    APIs of the extension."""
    commands = queue.Queue()
    answers = queue.Queue()

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = b""
            status = 200
            if self.path == "/command":
                body = json.dumps(commands.get()).encode()
            elif self.path.startswith("/redirect?"):
                status = 302
            self.send_response(status)
            if status == 302:
                self.send_header("Location", self.path.partition("?")[2])
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            answers.put(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
            self.send_response(200)
            self.send_header("Content-Length", "0")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()

        def log_message(self, *arguments):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_port}"

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as directory:
        profile = Path(directory) / "profile"
        (profile / "config").mkdir(parents=True)
        (profile / "config" / "Settings.json").write_text(json.dumps({"firstRunComplete": True}))
        registry = {"next_id": len(containers) + 1, "containers": containers}
        (profile / "config" / "Containers.json").write_text(json.dumps(registry))

        extension = Path(directory) / "extension"
        extension.mkdir()
        manifest = {
            "manifest_version": 2,
            "name": "Containers",
            "version": "1",
            "browser_specific_settings": {"gecko": {"id": "containers@example.com"}},
            "permissions": list(permissions),
            "background": {"scripts": ["background.js"]},
        }
        (extension / "manifest.json").write_text(json.dumps(manifest))
        (extension / "background.js").write_text((background + BACKGROUND).replace("URL", url))

        browser = subprocess.Popen(
            [binary, "--profile-path", profile, "--load-extension", extension, "--new-window", f"{url}/start"],
            env={**os.environ, "QT_QPA_PLATFORM": "offscreen"},
        )

        def call(path, *args):
            commands.put({"path": path, "args": args})
            answer = answers.get(timeout=40)
            assert browser.poll() is None, browser.returncode
            return answer

        try:
            yield url, call, profile
        finally:
            browser.terminate()
            browser.wait(20)


def wait_for_tabs(call, expected):
    """Waits until the tabs are the expected ones, as pairs of a URL and the ID of a cookie store."""
    deadline = time.monotonic() + 15
    while True:
        tabs = call("tabs.query", {})["result"]
        found = [(tab.get("url"), tab["cookieStoreId"]) for tab in tabs]
        if sorted(found) == sorted(expected):
            return {tab["url"]: tab["id"] for tab in tabs}
        assert time.monotonic() < deadline, (found, expected)
        time.sleep(0.1)


def main():
    containers = [{"id": 1, "name": "Work", "sites": ["localhost"]}, {"id": 2, "name": "Home"}]
    with run_browser(sys.argv[1], containers) as (url, call, _):
        site = url.replace("127.0.0.1", "localhost")
        outside = "firefox-default"
        work = "firefox-container-1"

        expected = [(f"{url}/start", outside)]
        start = wait_for_tabs(call, expected)[f"{url}/start"]

        # The site opens in its container, and the page that was to go there stays.
        call("tabs.update", start, {"url": f"{site}/from-ui"})
        expected.append((f"{site}/from-ui", work))
        wait_for_tabs(call, expected)

        # A page that goes there itself stays too.
        call("tabs.executeScript", start, {"code": f"location.href = '{site}/from-page'"})
        expected.append((f"{site}/from-page", work))
        wait_for_tabs(call, expected)

        # A tab that was opened just for the site leaves no blank one behind, also when another site redirects there.
        call("tabs.create", {"url": f"{url}/redirect?{site}/from-redirect"})
        expected.append((f"{site}/from-redirect", work))
        tabs = wait_for_tabs(call, expected)

        # In the container itself, the site and others open as anywhere.
        call("tabs.update", tabs[f"{site}/from-redirect"], {"url": f"{site}/inside"})
        expected[-1] = (f"{site}/inside", work)
        tabs = wait_for_tabs(call, expected)
        call("tabs.update", tabs[f"{site}/inside"], {"url": f"{url}/other"})
        expected[-1] = (f"{url}/other", work)
        wait_for_tabs(call, expected)

        # Nothing else moves once it settled.
        time.sleep(1)
        wait_for_tabs(call, expected)


if __name__ == "__main__":
    main()
