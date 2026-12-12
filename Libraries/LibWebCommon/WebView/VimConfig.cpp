/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <AK/LexicalPath.h>
#include <AK/StringBuilder.h>
#include <AK/Utf8View.h>
#include <LibCore/File.h>
#include <LibCore/StandardPaths.h>
#include <LibWebCommon/WebView/VimConfig.h>
#include <errno.h>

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
map gh nextScrollArea
map gf nextFrame
map gF mainFrame
map ]] goNext
map [[ goPrevious
map f LinkHints.activateMode
map F LinkHints.activateModeToOpenInNewTab
map yf LinkHints.activateModeToCopyLinkUrl
map yy copyCurrentUrl
map i enterInsertMode
map o Vomnibar.activate
map O Vomnibar.activateInNewTab
map ge Vomnibar.activateEditUrl
map gE Vomnibar.activateEditUrlInNewTab
map T Vomnibar.activateTabSelection
map : commandLine
map ? showHelp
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

ByteString VimConfig::user_config_path()
{
    return LexicalPath::join(Core::StandardPaths::config_directory(), "Ladybird"sv, "vimrc"sv).string();
}

ErrorOr<String> VimConfig::read_user_config()
{
    auto file = Core::File::open(user_config_path(), Core::File::OpenMode::Read);
    if (file.is_error()) {
        if (file.error().is_errno() && file.error().code() == ENOENT)
            return String {};
        return file.release_error();
    }
    auto contents = TRY(file.value()->read_until_eof());
    auto text = String::from_utf8(contents);
    if (text.is_error())
        return Error::from_string_literal("The vimrc is not UTF-8");
    return text.release_value();
}

static constexpr VimEngineCommandInfo s_engine_commands[] = {
    { VimEngineCommand::ScrollDown, "scrollDown"sv, "Scroll down"sv },
    { VimEngineCommand::ScrollUp, "scrollUp"sv, "Scroll up"sv },
    { VimEngineCommand::ScrollLeft, "scrollLeft"sv, "Scroll left"sv },
    { VimEngineCommand::ScrollRight, "scrollRight"sv, "Scroll right"sv },
    { VimEngineCommand::ScrollPageDown, "scrollPageDown"sv, "Scroll half a page down"sv },
    { VimEngineCommand::ScrollPageUp, "scrollPageUp"sv, "Scroll half a page up"sv },
    { VimEngineCommand::ScrollFullPageDown, "scrollFullPageDown"sv, "Scroll a page down"sv },
    { VimEngineCommand::ScrollFullPageUp, "scrollFullPageUp"sv, "Scroll a page up"sv },
    { VimEngineCommand::ScrollToTop, "scrollToTop"sv, "Scroll to the top"sv },
    { VimEngineCommand::ScrollToBottom, "scrollToBottom"sv, "Scroll to the bottom"sv },
    { VimEngineCommand::ScrollToLeft, "scrollToLeft"sv, "Scroll to the left edge"sv },
    { VimEngineCommand::ScrollToRight, "scrollToRight"sv, "Scroll to the right edge"sv },
    { VimEngineCommand::EnterInsertMode, "enterInsertMode"sv, "Insert mode: keys go to the page until Escape"sv },
    { VimEngineCommand::PassNextKey, "passNextKey"sv, "Pass the next key to the page"sv },
    { VimEngineCommand::FocusInput, "focusInput"sv, "Focus a text field"sv },
    { VimEngineCommand::NextScrollArea, "nextScrollArea"sv, "Choose the next area the keys scroll"sv },
    { VimEngineCommand::NextFrame, "nextFrame"sv, "Move the keys to the next frame"sv },
    { VimEngineCommand::MainFrame, "mainFrame"sv, "Move the keys back to the page's own frame"sv },
    { VimEngineCommand::GoNext, "goNext"sv, "Follow the page's link to its next page"sv },
    { VimEngineCommand::GoPrevious, "goPrevious"sv, "Follow the page's link to its previous page"sv },
    { VimEngineCommand::LinkHints, "LinkHints.activateMode"sv, "Follow a link"sv },
    { VimEngineCommand::LinkHintsToOpenInNewTab, "LinkHints.activateModeToOpenInNewTab"sv, "Open a link in a background tab"sv },
    { VimEngineCommand::LinkHintsToOpenInNewForegroundTab, "LinkHints.activateModeToOpenInNewForegroundTab"sv, "Open a link in a new tab"sv },
    { VimEngineCommand::LinkHintsToCopyLinkUrl, "LinkHints.activateModeToCopyLinkUrl"sv, "Copy a link's address"sv },
    { VimEngineCommand::ReloadVimrc, "reloadVimrc"sv, "Read the vimrc again"sv },
};

VimEngineCommandInfo const* find_vim_engine_command(StringView name)
{
    for (auto const& command : s_engine_commands) {
        if (command.name == name)
            return &command;
    }
    return nullptr;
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
                warnln("vimrc: unknown option '{}'", option);
            }
        } else if (directive == "exclude"sv && parts.size() >= 2) {
            excluded_url_patterns.append(MUST(String::from_utf8(parts[1])));
        } else {
            warnln("vimrc: can't read the line '{}'", line);
        }
    }
}

}
