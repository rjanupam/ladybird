/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Types.h>

namespace Ladybird {

class Tab;

// The browser's commands, which the vim keys run, and which the command line runs and lists. Each has a name for the
// command line, a few shorter names, and the names the vimrc knows it by, which are Vimium's where Vimium has the
// command.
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
    };
    Argument argument { Argument::None };
    // Whether the command line lists it. Some commands are only for the vim keys.
    bool is_listed { true };
};

ReadonlySpan<BrowserCommand> browser_commands();
// Finds a command by any of its names.
BrowserCommand const* find_browser_command(StringView name);

// Runs the command on the tab, which is the current tab of its window. Returns false for a command it doesn't know.
bool run_browser_command(Tab&, StringView name, String const& argument, u32 count);

}
