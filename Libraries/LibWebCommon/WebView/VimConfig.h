/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/HashMap.h>
#include <AK/HashTable.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <LibWebCommon/Export.h>

namespace WebView {

// The vim keys' config, as a vimrc sets it. The engine reads it to handle the keys, and the browser's chrome reads it to
// show which keys do what.
//
//     " A comment.
//     map <characters> <command> [argument]
//     unmap <keys>
//     unmapAll
//     set enabled true|false
//     set scrollstep <pixels>
//     set hintchars <characters>
//     exclude <url pattern with * wildcards>
struct VimBinding {
    String command;
    String argument;
};

struct WEBCOMMON_API VimConfig {
    bool enabled { true };
    int scroll_step { 60 };
    String hint_characters;
    HashMap<String, VimBinding> mappings;
    // Every start of a mapping's keys but the whole of them, such as "g" for "gg".
    HashTable<String> prefixes;
    Vector<String> excluded_url_patterns;

    // The defaults, then the user's vimrc over them.
    static VimConfig parse(StringView user_config);
    static StringView default_config();

    // The user's vimrc. One that isn't there is an empty one.
    static ByteString user_config_path();
    static ErrorOr<String> read_user_config();

private:
    void parse_into(StringView text);
};

// The commands the engine runs on the page itself. A vimrc maps keys to these, and to the browser's own commands.
enum class VimEngineCommand : u8 {
    ScrollDown,
    ScrollUp,
    ScrollLeft,
    ScrollRight,
    ScrollPageDown,
    ScrollPageUp,
    ScrollFullPageDown,
    ScrollFullPageUp,
    ScrollToTop,
    ScrollToBottom,
    ScrollToLeft,
    ScrollToRight,
    EnterInsertMode,
    PassNextKey,
    FocusInput,
    NextScrollArea,
    NextFrame,
    MainFrame,
    GoNext,
    GoPrevious,
    LinkHints,
    LinkHintsToOpenInNewTab,
    LinkHintsToOpenInNewForegroundTab,
    LinkHintsToCopyLinkUrl,
    // NB: The Hub reads the vimrc for the pages, so the engine passes this on to it.
    ReloadVimrc,
};

struct VimEngineCommandInfo {
    VimEngineCommand command;
    // The name a vimrc maps keys to, which is Vimium's.
    StringView name;
    StringView description;
};

WEBCOMMON_API VimEngineCommandInfo const* find_vim_engine_command(StringView name);

// The mode of a page's vim keys, as the browser's status bar shows it.
enum class VimKeysMode : u8 {
    // The keys are off, or off for the page's address.
    Off,
    Normal,
    // Keys go to the page: until Escape, or while a text field has the focus.
    Insert,
    // The next key goes to the page.
    PassNextKey,
    Hints,
};

}
