/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <LibURL/URL.h>
#include <LibWebCommon/WebView/VimConfig.h>
#include <LibWebView/OmniboxEngagement.h>

namespace Ladybird {

class Tab;

// The browser's commands, which the vim keys and the status bar's command line run. Each has a name for the command
// line, a few shorter names, and the names the vimrc knows it by, which are Vimium's where Vimium has the command.
struct BrowserCommand {
    StringView name;
    // Other names for the command line, such as "o" for "open".
    ReadonlySpan<StringView> aliases;
    // The names a vimrc maps keys to.
    ReadonlySpan<StringView> vim_names;
    StringView description;
    // What the command line completes the argument from, if the command takes one.
    enum class Argument : u8 {
        None,
        Location,
        Tab,
        Text,
        // A key binding, for help.
        Binding,
        // One of the window's layouts.
        Layout,
        // One of the containers kept in the profile.
        Container,
    };
    Argument argument { Argument::None };
    // Whether the command line lists it. Some commands are only for the vim keys.
    bool is_listed { true };
};

ReadonlySpan<BrowserCommand> browser_commands();
// Finds a command by any of its names.
BrowserCommand const* find_browser_command(StringView name);

// Runs the command on the tab, which is the current tab of its window. Returns false for a command it doesn't know.
// A location chosen from the command line's completions says whether it is an address or a search.
bool run_browser_command(Tab&, StringView name, String const& argument, u32 count, Optional<WebView::OmniboxDestinationKind> = {});

// Whether the vim keys are on in Settings.
bool vim_keys_enabled();

// The vim keys' config, from the defaults and the vimrc.
WebView::VimConfig const& current_vim_config();
// Reads the vimrc again, as "gr" asks.
void reload_vim_config();
// The keys bound to the command, shortest first.
Vector<String> vim_keys_for_command(BrowserCommand const&);
// What a binding does, in a few words, for commands of the browser and of the engine alike.
String describe_vim_binding(WebView::VimBinding const&);

// Where text typed for "open" goes: an address, or a search with the search engine.
struct ResolvedLocation {
    String input;
    Optional<URL::URL> url;
    WebView::OmniboxDestinationKind destination_kind { WebView::OmniboxDestinationKind::URL };
};
ResolvedLocation resolve_location(String input, Optional<WebView::OmniboxDestinationKind> = {});

}
