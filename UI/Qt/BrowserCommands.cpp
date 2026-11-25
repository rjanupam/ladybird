/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserCommands.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QAction>

namespace Ladybird {

using Argument = BrowserCommand::Argument;

// NB: The spans below point at these, so they live as long as the program.
static constexpr StringView s_open_aliases[] = { "o"sv, "e"sv, "edit"sv };
static constexpr StringView s_open_vim[] = { "Vomnibar.activate"sv };
static constexpr StringView s_tabopen_aliases[] = { "t"sv, "tabnew"sv, "tabedit"sv };
static constexpr StringView s_tabopen_vim[] = { "Vomnibar.activateInNewTab"sv };
static constexpr StringView s_edit_url_vim[] = { "Vomnibar.activateEditUrl"sv };
static constexpr StringView s_edit_url_in_new_tab_vim[] = { "Vomnibar.activateEditUrlInNewTab"sv };
static constexpr StringView s_back_vim[] = { "goBack"sv };
static constexpr StringView s_forward_vim[] = { "goForward"sv };
static constexpr StringView s_reload_aliases[] = { "r"sv };
static constexpr StringView s_reload_vim[] = { "reload"sv };
static constexpr StringView s_reload_hard_aliases[] = { "reload!"sv, "r!"sv };
static constexpr StringView s_new_tab_vim[] = { "createTab"sv };
static constexpr StringView s_close_aliases[] = { "q"sv, "quit"sv, "tabclose"sv };
static constexpr StringView s_close_vim[] = { "removeTab"sv };
static constexpr StringView s_restore_aliases[] = { "undo"sv, "reopen"sv };
static constexpr StringView s_restore_vim[] = { "restoreTab"sv };
static constexpr StringView s_next_tab_aliases[] = { "tabnext"sv, "tn"sv, "bn"sv };
static constexpr StringView s_next_tab_vim[] = { "nextTab"sv };
static constexpr StringView s_previous_tab_aliases[] = { "tabprevious"sv, "tabprev"sv, "tp"sv, "bp"sv };
static constexpr StringView s_previous_tab_vim[] = { "previousTab"sv };
static constexpr StringView s_duplicate_aliases[] = { "tabduplicate"sv };
static constexpr StringView s_duplicate_vim[] = { "duplicateTab"sv };
static constexpr StringView s_move_left_vim[] = { "moveTabLeft"sv };
static constexpr StringView s_move_right_vim[] = { "moveTabRight"sv };
static constexpr StringView s_copy_url_aliases[] = { "yank"sv };
static constexpr StringView s_copy_url_vim[] = { "copyCurrentUrl"sv };
static constexpr StringView s_copy_text_vim[] = { "copyText"sv };
static constexpr StringView s_find_aliases[] = { "/"sv };
static constexpr StringView s_find_vim[] = { "enterFindMode"sv };
static constexpr StringView s_find_next_vim[] = { "performFind"sv };
static constexpr StringView s_find_previous_vim[] = { "performBackwardsFind"sv };
static constexpr StringView s_zoom_in_vim[] = { "zoomIn"sv };
static constexpr StringView s_zoom_out_vim[] = { "zoomOut"sv };
static constexpr StringView s_zoom_reset_vim[] = { "zoomReset"sv };

static constexpr BrowserCommand s_commands[] = {
    { "open"sv, s_open_aliases, s_open_vim, "Open an address or search in this tab"sv, Argument::Location },
    { "tabopen"sv, s_tabopen_aliases, s_tabopen_vim, "Open an address or search in a new tab"sv, Argument::Location },
    { "edit-url"sv, {}, s_edit_url_vim, "Edit the address of this page"sv },
    { "edit-url-in-new-tab"sv, {}, s_edit_url_in_new_tab_vim, "Edit the address of this page, for a new tab"sv },
    { "back"sv, {}, s_back_vim, "Go back in history"sv },
    { "forward"sv, {}, s_forward_vim, "Go forward in history"sv },
    { "reload"sv, s_reload_aliases, s_reload_vim, "Reload the page"sv },
    { "reload-hard"sv, s_reload_hard_aliases, {}, "Reload the page without the cache"sv },
    { "new-tab"sv, {}, s_new_tab_vim, "Open a new tab"sv },
    { "close"sv, s_close_aliases, s_close_vim, "Close this tab"sv },
    { "restore"sv, s_restore_aliases, s_restore_vim, "Reopen the last closed tab"sv },
    { "next-tab"sv, s_next_tab_aliases, s_next_tab_vim, "Go to the next tab"sv },
    { "previous-tab"sv, s_previous_tab_aliases, s_previous_tab_vim, "Go to the previous tab"sv },
    { "duplicate"sv, s_duplicate_aliases, s_duplicate_vim, "Duplicate this tab"sv },
    { "move-tab-left"sv, {}, s_move_left_vim, "Move this tab to the left"sv },
    { "move-tab-right"sv, {}, s_move_right_vim, "Move this tab to the right"sv },
    { "copy-url"sv, s_copy_url_aliases, s_copy_url_vim, "Copy the address of this page"sv },
    { "copy-text"sv, {}, s_copy_text_vim, "Copy text"sv, Argument::Text, false },
    { "find"sv, s_find_aliases, s_find_vim, "Find in page"sv },
    { "find-next"sv, {}, s_find_next_vim, "Find the next match"sv },
    { "find-previous"sv, {}, s_find_previous_vim, "Find the previous match"sv },
    { "zoom-in"sv, {}, s_zoom_in_vim, "Zoom in"sv },
    { "zoom-out"sv, {}, s_zoom_out_vim, "Zoom out"sv },
    { "zoom-reset"sv, {}, s_zoom_reset_vim, "Reset the zoom"sv },
};

ReadonlySpan<BrowserCommand> browser_commands()
{
    return s_commands;
}

BrowserCommand const* find_browser_command(StringView name)
{
    for (auto const& command : s_commands) {
        if (command.name == name)
            return &command;
        for (auto alias : command.aliases) {
            if (alias == name)
                return &command;
        }
        for (auto vim_name : command.vim_names) {
            if (vim_name == name)
                return &command;
        }
    }
    return nullptr;
}

bool run_browser_command(Tab& tab, StringView name, String const& argument, u32 count)
{
    auto const* command = find_browser_command(name);
    if (!command)
        return false;

    auto& application = Application::the();
    auto* window = tab.browser_window();
    auto repeat = [&](auto action) {
        for (u32 i = 0; i < clamp(count, 1u, 100u); ++i)
            action();
    };
    // NB: The application's actions act on the active tab, which is this one: commands come only for the current tab of
    //     the active window. They do what their shortcuts do, so the two never drift apart.
    auto trigger = [&](QAction* action) {
        if (action)
            action->trigger();
    };
    auto activate_tab = [&](int index) {
        if (window && index >= 0 && index < window->tab_count())
            window->activate_tab(index);
    };
    auto move_tab = [&](int offset) {
        if (!window)
            return;
        auto index = window->tab_index(&tab);
        if (index < 0)
            return;
        auto new_index = clamp(index + offset, 0, window->tab_count() - 1);
        if (new_index != index)
            window->move_tab(index, new_index);
    };
    // NB: Without a command line, a location is typed into the address field, so that is where open and its kindred go.
    auto edit_location_in_new_tab = [&] {
        if (!window)
            return;
        auto& new_tab = window->create_new_tab(Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
        new_tab.focus_location_editor();
    };

    auto const& command_name = command->name;

    if (command_name == "open"sv || command_name == "edit-url"sv) {
        tab.focus_location_editor();
    } else if (command_name == "tabopen"sv || command_name == "edit-url-in-new-tab"sv) {
        edit_location_in_new_tab();
    } else if (command_name == "back"sv) {
        if (count == 1)
            trigger(application.navigate_back_action());
        else
            tab.view().traverse_the_history_by_delta(-static_cast<int>(min(count, 100u)));
    } else if (command_name == "forward"sv) {
        if (count == 1)
            trigger(application.navigate_forward_action());
        else
            tab.view().traverse_the_history_by_delta(static_cast<int>(min(count, 100u)));
    } else if (command_name == "reload"sv) {
        trigger(argument == "hard"sv ? application.reload_bypassing_cache_action() : application.reload_action());
    } else if (command_name == "reload-hard"sv) {
        trigger(application.reload_bypassing_cache_action());
    } else if (command_name == "new-tab"sv) {
        trigger(application.new_tab_action());
    } else if (command_name == "close"sv) {
        if (window)
            window->request_to_close_tab(window->tab_index(&tab));
    } else if (command_name == "restore"sv) {
        repeat([&] { trigger(application.reopen_recently_closed_tab_action()); });
    } else if (command_name == "next-tab"sv) {
        if (window)
            repeat([&] { window->open_next_tab(); });
    } else if (command_name == "previous-tab"sv) {
        if (window)
            repeat([&] { window->open_previous_tab(); });
    } else if (command_name == "duplicate"sv) {
        if (window)
            window->duplicate_tab(tab);
    } else if (command_name == "move-tab-left"sv) {
        move_tab(-static_cast<int>(min(count, 100u)));
    } else if (command_name == "move-tab-right"sv) {
        move_tab(static_cast<int>(min(count, 100u)));
    } else if (command_name == "copy-url"sv) {
        application.set_clipboard_text(tab.url().serialize());
    } else if (command_name == "copy-text"sv) {
        application.set_clipboard_text(argument);
    } else if (command_name == "find"sv) {
        trigger(application.find_in_page_action());
    } else if (command_name == "find-next"sv) {
        repeat([&] { tab.find_next(); });
    } else if (command_name == "find-previous"sv) {
        repeat([&] { tab.find_previous(); });
    } else if (command_name == "zoom-in"sv) {
        repeat([&] { trigger(application.zoom_in_action()); });
    } else if (command_name == "zoom-out"sv) {
        repeat([&] { trigger(application.zoom_out_action()); });
    } else if (command_name == "zoom-reset"sv) {
        trigger(application.reset_zoom_action());
    } else {
        VERIFY_NOT_REACHED();
    }
    return true;
}

}
