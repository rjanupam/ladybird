#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import json
import runpy
import sys
import time
from pathlib import Path

helpers = runpy.run_path(str(Path(__file__).with_name("test-container-sites.py")))

BACKGROUND = """
const seen = [];
var recorded = { events: () => seen };
for (const name of ["onCreated", "onUpdated", "onRemoved"])
    browser.contextualIdentities[name].addListener(({ contextualIdentity }) => {
        seen.push([name, contextualIdentity.cookieStoreId, contextualIdentity.name, contextualIdentity.color]);
    });
browser.webRequest.onBeforeRequest.addListener(({ url, cookieStoreId }) => {
    if (url.includes("/seen")) seen.push(["request", cookieStoreId]);
}, { urls: ["<all_urls>"], types: ["main_frame"] });
"""


def main():
    containers = [{"id": 1, "name": "Work", "color": "red", "icon": "briefcase", "sites": ["localhost"]}]
    permissions = ("tabs", "<all_urls>", "cookies", "contextualIdentities", "webRequest")
    with helpers["run_browser"](sys.argv[1], containers, permissions, BACKGROUND) as (url, call, profile):
        wait_for_tabs = helpers["wait_for_tabs"]
        registry = profile / "config" / "Containers.json"

        def stored():
            return [container["name"] for container in json.loads(registry.read_text())["containers"]]

        start = (f"{url}/start", "firefox-default")
        wait_for_tabs(call, [start])

        work = {
            "cookieStoreId": "firefox-container-1",
            "name": "Work",
            "color": "red",
            "colorCode": "#ff613d",
            "icon": "briefcase",
            "iconUrl": "resource://usercontext-content/briefcase.svg",
        }
        assert call("contextualIdentities.get", "firefox-container-1") == {"result": work}
        assert call("contextualIdentities.query", {}) == {"result": [work]}
        assert call("contextualIdentities.getSupportedColors") == {
            "result": ["blue", "turquoise", "green", "yellow", "orange", "red", "pink", "purple", "toolbar"]
        }
        assert call("contextualIdentities.getSupportedIcons") == {
            "result": [
                "fingerprint",
                "briefcase",
                "dollar",
                "cart",
                "circle",
                "gift",
                "vacation",
                "food",
                "fruit",
                "pet",
                "tree",
                "chill",
                "fence",
            ]
        }

        # The containers of extensions are those of the user, and of the profile.
        bank = call("contextualIdentities.create", {"name": "Bank", "color": "green", "icon": "dollar"})["result"]
        assert bank["cookieStoreId"] == "firefox-container-2", bank
        assert call("contextualIdentities.update", bank["cookieStoreId"], {"color": "blue"})["result"]["color"] == "blue"
        assert "error" in call("contextualIdentities.update", bank["cookieStoreId"], {"color": "beige"})
        assert stored() == ["Work", "Bank"]
        assert call("contextualIdentities.move", bank["cookieStoreId"], 0) == {"result": None}
        assert stored() == ["Bank", "Work"]

        # Tabs and windows open in the container that the extension names, which keeps its cookies apart.
        created = call("tabs.create", {"url": f"{url}/seen", "cookieStoreId": bank["cookieStoreId"]})
        assert created["result"]["cookieStoreId"] == bank["cookieStoreId"], created
        window = call("windows.create", {"url": f"{url}/window", "cookieStoreId": bank["cookieStoreId"]})
        assert window["result"]["tabs"][0]["cookieStoreId"] == bank["cookieStoreId"], window
        in_bank = [(f"{url}/seen", bank["cookieStoreId"]), (f"{url}/window", bank["cookieStoreId"])]
        wait_for_tabs(call, [start, *in_bank])
        found = call("tabs.query", {"cookieStoreId": bank["cookieStoreId"]})["result"]
        assert len(found) == 2, found
        call("cookies.set", {"url": url, "name": "a", "value": "b", "storeId": bank["cookieStoreId"]})
        assert len(call("cookies.getAll", {"storeId": bank["cookieStoreId"]})["result"]) == 1
        assert call("cookies.getAll", {})["result"] == []
        missing = call("tabs.create", {"url": f"{url}/seen", "cookieStoreId": "firefox-container-9"})
        assert missing == {"error": "No cookie store exists with ID firefox-container-9"}, missing

        # An extension that names a container has it, also for a site that always opens in another.
        site = url.replace("127.0.0.1", "localhost")
        call("tabs.create", {"url": f"{site}/kept", "cookieStoreId": "firefox-default"})
        kept = (f"{site}/kept", "firefox-default")
        wait_for_tabs(call, [start, *in_bank, kept])

        # The tabs of a container close as it is removed.
        removed = call("contextualIdentities.remove", bank["cookieStoreId"])
        assert removed["result"]["name"] == "Bank", removed
        wait_for_tabs(call, [start, kept])
        assert stored() == ["Work"]
        assert not (profile / "data" / "Containers" / "2").exists()
        assert "error" in call("contextualIdentities.get", bank["cookieStoreId"])

        expected = [
            ["onCreated", "firefox-container-2", "Bank", "green"],
            ["onUpdated", "firefox-container-2", "Bank", "blue"],
            ["request", "firefox-container-2"],
            ["onRemoved", "firefox-container-2", "Bank", "blue"],
        ]
        deadline = time.monotonic() + 5
        while (events := call("recorded.events")["result"]) != expected:
            assert time.monotonic() < deadline, events
            time.sleep(0.1)


if __name__ == "__main__":
    main()
