#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import fcntl
import http.server
import json
import os
import pty
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time

# The page tells the server what the keys did to it, and which of them it saw.
PAGE = b"""<!DOCTYPE html>
<body style="height: 9000px">
<div style="position: fixed"><a href="#followed">link</a> <input></div>
<script>
    const keys = [];
    addEventListener("keydown", event => keys.push(event.key));
    setInterval(() => {
        const state = { y: scrollY, hash: location.hash, value: document.querySelector("input").value, keys };
        fetch("/state", { method: "POST", body: JSON.stringify(state) });
    }, 50);
</script>"""

state = {}


class Handler(http.server.BaseHTTPRequestHandler):
    def respond(self, body):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.respond(PAGE)

    def do_POST(self):
        state.update(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
        self.respond(b"")

    def log_message(self, *arguments):
        pass


def discard_output(terminal):
    try:
        while os.read(terminal, 65536):
            pass
    except OSError:
        pass


def main():
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    # The vim keys are off under WebDriver, whose tests type keys of their own, so the keys are typed into a terminal.
    terminal, browser_terminal = pty.openpty()
    fcntl.ioctl(browser_terminal, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 100, 1000, 800))
    threading.Thread(target=discard_output, args=(terminal,), daemon=True).start()

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as directory:
        browser = subprocess.Popen(
            [
                sys.argv[1],
                "--headless=terminal",
                "--force-cpu-painting",
                "--profile-path",
                f"{directory}/profile",
                f"http://127.0.0.1:{server.server_port}/",
            ],
            stdin=browser_terminal,
            stdout=browser_terminal,
            # The user's own vimrc is not to change the keys.
            env={**os.environ, "XDG_CONFIG_HOME": directory, "TMPDIR": directory, "TERM": "xterm-kitty"},
            start_new_session=True,
        )

        def wait_until(condition, what):
            deadline = time.monotonic() + 20
            while not (state and condition()):
                assert browser.poll() is None, browser.returncode
                assert time.monotonic() < deadline, (what, state)
                time.sleep(0.05)

        def press(keys):
            os.write(terminal, keys.encode())

        try:
            wait_until(lambda: True, "The page loads")

            press("G")
            wait_until(lambda: state["y"] > 5000, "G scrolls to the bottom")
            press("gg")
            wait_until(lambda: state["y"] == 0, "gg scrolls to the top")
            press("3j")
            wait_until(lambda: state["y"] > 0, "j scrolls down")

            # Of the two hints, "a" is the link's and "s" the text field's. The page has seen none of the keys so far.
            press("f")
            time.sleep(0.5)
            press("a")
            wait_until(lambda: state["hash"] == "#followed", "f follows a link")
            assert state["keys"] == [], state

            # A text field that the user focused takes the keys, until Escape.
            press("gi")
            time.sleep(0.5)
            press("jG")
            wait_until(lambda: state["value"] == "jG", "gi focuses the text field")
            press("\x1b")
            time.sleep(0.5)
            press("G")
            wait_until(lambda: state["y"] > 5000, "Escape leaves the text field")
            assert state["value"] == "jG", state
        finally:
            browser.terminate()
            browser.wait(20)


if __name__ == "__main__":
    main()
