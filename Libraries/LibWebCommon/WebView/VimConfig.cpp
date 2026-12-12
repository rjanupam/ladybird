/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <AK/StringBuilder.h>
#include <AK/Utf8View.h>
#include <LibWebCommon/WebView/VimConfig.h>

namespace WebView {

StringView VimConfig::default_config()
{
    // NB: These follow Vimium's defaults, so its keys carry over.
    return R"~~~(
map j scrollDown
map k scrollUp
map h scrollLeft
map l scrollRight
map gg scrollToTop
map G scrollToBottom
map zH scrollToLeft
map zL scrollToRight
map d scrollPageDown
map u scrollPageUp
map r reload
map R reload hard
map H goBack
map L goForward
map gi focusInput
map f LinkHints.activateMode
map F LinkHints.activateModeToOpenInNewTab
map yf LinkHints.activateModeToCopyLinkUrl
map yy copyCurrentUrl
map i enterInsertMode
map o Vomnibar.activate
map O Vomnibar.activateInNewTab
map / enterFindMode
map n performFind
map N performBackwardsFind
map t createTab
map yt duplicateTab
map J previousTab
map K nextTab
map gT previousTab
map gt nextTab
map x removeTab
map X restoreTab
map gr reloadVimrc
map << moveTabLeft
map >> moveTabRight
map zi zoomIn
map zo zoomOut
map z0 zoomReset
set hintchars sadfjklewcmpgh
)~~~"sv;
}

VimConfig VimConfig::parse(StringView user_config)
{
    VimConfig config;
    config.parse_into(default_config());
    config.parse_into(user_config);

    for (auto const& mapping : config.mappings) {
        auto keys = mapping.key.bytes_as_string_view();
        Utf8View view { keys };
        for (auto it = view.begin(); it != view.end(); ++it) {
            if (auto length = view.byte_offset_of(it); length > 0)
                config.prefixes.set(MUST(String::from_utf8(keys.substring_view(0, length))));
        }
    }
    return config;
}

void VimConfig::parse_into(StringView text)
{
    for (auto raw_line : text.split_view('\n')) {
        auto line = raw_line.trim_whitespace();
        if (line.is_empty() || line.starts_with('"') || line.starts_with('#'))
            continue;

        auto parts = line.split_view_if([](char c) { return is_ascii_space(c); });
        auto directive = parts[0];

        if (directive == "map"sv && parts.size() >= 3) {
            StringBuilder argument;
            for (size_t i = 3; i < parts.size(); ++i) {
                if (i > 3)
                    argument.append(' ');
                argument.append(parts[i]);
            }
            mappings.set(MUST(String::from_utf8(parts[1])), { MUST(String::from_utf8(parts[2])), argument.to_string_without_validation() });
        } else if (directive == "unmap"sv && parts.size() >= 2) {
            mappings.remove(MUST(String::from_utf8(parts[1])));
        } else if (directive.equals_ignoring_ascii_case("unmapAll"sv)) {
            mappings.clear();
        } else if (directive == "set"sv && parts.size() >= 2) {
            auto option = parts[1];
            auto value = parts.size() >= 3 ? parts[2] : "true"sv;
            if (option == "enabled"sv) {
                enabled = value.is_one_of("true"sv, "on"sv, "1"sv, "yes"sv);
            } else if (option == "scrollstep"sv) {
                if (auto step = value.to_number<int>(); step.has_value() && *step > 0)
                    scroll_step = *step;
            } else if (option == "hintchars"sv) {
                if (value.length() >= 2)
                    hint_characters = MUST(String::from_utf8(value)).to_ascii_lowercase();
            } else {
                dbgln("vimrc: unknown option '{}'", option);
            }
        } else if (directive == "exclude"sv && parts.size() >= 2) {
            excluded_url_patterns.append(MUST(String::from_utf8(parts[1])));
        } else {
            dbgln("vimrc: can't read the line '{}'", line);
        }
    }
}

}
