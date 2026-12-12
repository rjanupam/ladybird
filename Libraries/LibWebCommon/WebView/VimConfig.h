/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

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

private:
    void parse_into(StringView text);
};

}
