/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/QuickSort.h>
#include <LibURL/InternalURLs.h>
#include <LibWebView/Omnibox.h>
#include <LibWebView/URL.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/Bookmarks.h>
#include <UI/Qt/BrowserCommands.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Containers.h>
#include <UI/Qt/StatusBar.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <UI/Qt/WebContentView.h>

#include <QAction>
#include <QPoint>

namespace Ladybird {

using Argument = BrowserCommand::Argument;

// NB: The spans below point at these, so they live as long as the program.
static constexpr StringView s_open_aliases[] = { "o"sv, "e"sv, "edit"sv };
static constexpr StringView s_open_vim[] = { "Vomnibar.activate"sv };
static constexpr StringView s_tabopen_aliases[] = { "t"sv, "tabnew"sv, "tabedit"sv };
static constexpr StringView s_tabopen_vim[] = { "Vomnibar.activateInNewTab"sv };
static constexpr StringView s_edit_url_vim[] = { "Vomnibar.activateEditUrl"sv };
static constexpr StringView s_edit_url_in_new_tab_vim[] = { "Vomnibar.activateEditUrlInNewTab"sv };
static constexpr StringView s_tab_aliases[] = { "b"sv, "buffer"sv };
static constexpr StringView s_tab_vim[] = { "Vomnibar.activateTabSelection"sv };
static constexpr StringView s_command_line_vim[] = { "commandLine"sv };
static constexpr StringView s_back_vim[] = { "goBack"sv };
static constexpr StringView s_forward_vim[] = { "goForward"sv };
static constexpr StringView s_home_aliases[] = { "start"sv };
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
static constexpr StringView s_first_tab_vim[] = { "firstTab"sv };
static constexpr StringView s_last_tab_vim[] = { "lastTab"sv };
static constexpr StringView s_duplicate_aliases[] = { "tabduplicate"sv };
static constexpr StringView s_duplicate_vim[] = { "duplicateTab"sv };
static constexpr StringView s_move_left_vim[] = { "moveTabLeft"sv };
static constexpr StringView s_move_right_vim[] = { "moveTabRight"sv };
static constexpr StringView s_pin_vim[] = { "togglePinTab"sv };
static constexpr StringView s_copy_url_aliases[] = { "yank"sv };
static constexpr StringView s_copy_url_vim[] = { "copyCurrentUrl"sv };
static constexpr StringView s_copy_text_vim[] = { "copyText"sv };
static constexpr StringView s_find_aliases[] = { "/"sv };
static constexpr StringView s_find_vim[] = { "enterFindMode"sv };
static constexpr StringView s_nohlsearch_aliases[] = { "noh"sv, "nohl"sv };
static constexpr StringView s_find_next_vim[] = { "performFind"sv };
static constexpr StringView s_find_previous_vim[] = { "performBackwardsFind"sv };
static constexpr StringView s_zoom_in_vim[] = { "zoomIn"sv };
static constexpr StringView s_zoom_out_vim[] = { "zoomOut"sv };
static constexpr StringView s_zoom_reset_vim[] = { "zoomReset"sv };
static constexpr StringView s_new_window_aliases[] = { "window"sv, "winopen"sv };
static constexpr StringView s_private_window_aliases[] = { "private"sv };
static constexpr StringView s_close_window_aliases[] = { "close-win"sv };
static constexpr StringView s_open_file_aliases[] = { "file"sv };
static constexpr StringView s_search_tabs_aliases[] = { "all-tabs"sv };
static constexpr StringView s_view_source_aliases[] = { "source"sv, "src"sv };
static constexpr StringView s_devtools_aliases[] = { "inspector"sv };
static constexpr StringView s_task_manager_aliases[] = { "tasks"sv };
static constexpr StringView s_bookmark_aliases[] = { "bm"sv };
static constexpr StringView s_bookmark_all_aliases[] = { "mark-all"sv };
static constexpr StringView s_bookmark_bar_aliases[] = { "bookmarks-bar"sv };
static constexpr StringView s_clear_data_aliases[] = { "clear-browsing-data"sv };
static constexpr StringView s_report_issue_aliases[] = { "report"sv };
static constexpr StringView s_mute_aliases[] = { "mute-tab"sv };
static constexpr StringView s_unload_aliases[] = { "unload-tab"sv };
static constexpr StringView s_close_other_tabs_aliases[] = { "close-others"sv };
static constexpr StringView s_close_following_tabs_aliases[] = { "close-after"sv };
static constexpr StringView s_move_to_new_window_aliases[] = { "detach"sv };
static constexpr StringView s_containers_aliases[] = { "manage-containers"sv };
static constexpr StringView s_container_tab_aliases[] = { "new-container-tab"sv };
static constexpr StringView s_reopen_in_container_aliases[] = { "reopen-container"sv };
static constexpr StringView s_layout_vim[] = { "setLayout"sv };
static constexpr StringView s_status_bar_vim[] = { "toggleStatusBar"sv };
static constexpr StringView s_help_aliases[] = { "?"sv, "h"sv };
static constexpr StringView s_help_vim[] = { "showHelp"sv };
static constexpr StringView s_quit_aliases[] = { "qa"sv, "qall"sv };
static constexpr StringView s_echo_vim[] = { "echo"sv };

static constexpr BrowserCommand s_commands[] = {
    { "open"sv, s_open_aliases, s_open_vim, "Open an address or search in this tab"sv, Argument::Location },
    { "tabopen"sv, s_tabopen_aliases, s_tabopen_vim, "Open an address or search in a new tab"sv, Argument::Location },
    { "edit-url"sv, {}, s_edit_url_vim, "Edit the address of this page"sv },
    { "edit-url-in-new-tab"sv, {}, s_edit_url_in_new_tab_vim, "Edit the address of this page, for a new tab"sv },
    { "tab"sv, s_tab_aliases, s_tab_vim, "Switch to a tab by its number, title or address"sv, Argument::Tab },
    { "command-line"sv, {}, s_command_line_vim, "Open the command line"sv, Argument::None, false },
    { "back"sv, {}, s_back_vim, "Go back in history"sv },
    { "forward"sv, {}, s_forward_vim, "Go forward in history"sv },
    { "home"sv, s_home_aliases, {}, "Go to the home page"sv },
    { "reload"sv, s_reload_aliases, s_reload_vim, "Reload the page"sv },
    { "reload-hard"sv, s_reload_hard_aliases, {}, "Reload the page without the cache"sv },
    { "stop"sv, {}, {}, "Stop loading the page"sv },
    { "new-tab"sv, {}, s_new_tab_vim, "Open a new tab"sv },
    { "container-tab"sv, s_container_tab_aliases, {}, "Open a new tab in a container"sv, Argument::Container },
    { "containers"sv, s_containers_aliases, {}, "Manage the containers"sv },
    { "close"sv, s_close_aliases, s_close_vim, "Close this tab"sv },
    { "close-window"sv, s_close_window_aliases, {}, "Close this window"sv },
    { "restore"sv, s_restore_aliases, s_restore_vim, "Reopen the last closed tab"sv },
    { "open-file"sv, s_open_file_aliases, {}, "Open a file"sv },
    { "search-tabs"sv, s_search_tabs_aliases, {}, "Search the window's tabs"sv },
    { "next-tab"sv, s_next_tab_aliases, s_next_tab_vim, "Go to the next tab"sv },
    { "previous-tab"sv, s_previous_tab_aliases, s_previous_tab_vim, "Go to the previous tab"sv },
    { "first-tab"sv, {}, s_first_tab_vim, "Go to the first tab"sv },
    { "last-tab"sv, {}, s_last_tab_vim, "Go to the last tab"sv },
    { "duplicate"sv, s_duplicate_aliases, s_duplicate_vim, "Duplicate this tab"sv },
    { "reopen-in-container"sv, s_reopen_in_container_aliases, {}, "Reopen this page in a container"sv, Argument::Container },
    { "move-tab-left"sv, {}, s_move_left_vim, "Move this tab to the left"sv },
    { "move-tab-right"sv, {}, s_move_right_vim, "Move this tab to the right"sv },
    { "pin"sv, {}, s_pin_vim, "Pin or unpin this tab"sv },
    { "mute"sv, s_mute_aliases, {}, "Mute or unmute this tab"sv },
    { "unload"sv, s_unload_aliases, {}, "Unload this tab"sv },
    { "close-other-tabs"sv, s_close_other_tabs_aliases, {}, "Close the other tabs"sv },
    { "close-following-tabs"sv, s_close_following_tabs_aliases, {}, "Close the tabs after this one"sv },
    { "move-to-new-window"sv, s_move_to_new_window_aliases, {}, "Move this tab to a new window"sv },
    { "copy-url"sv, s_copy_url_aliases, s_copy_url_vim, "Copy the address of this page"sv },
    { "copy-text"sv, {}, s_copy_text_vim, "Copy text"sv, Argument::Text, false },
    { "find"sv, s_find_aliases, s_find_vim, "Find in page"sv },
    { "find-next"sv, {}, s_find_next_vim, "Find the next match"sv },
    { "nohlsearch"sv, s_nohlsearch_aliases, {}, "Clear the search and its highlights"sv },
    { "find-previous"sv, {}, s_find_previous_vim, "Find the previous match"sv },
    { "zoom-in"sv, {}, s_zoom_in_vim, "Zoom in"sv },
    { "zoom-out"sv, {}, s_zoom_out_vim, "Zoom out"sv },
    { "zoom-reset"sv, {}, s_zoom_reset_vim, "Reset the zoom"sv },
    { "new-window"sv, s_new_window_aliases, {}, "Open a new window"sv },
    { "private-window"sv, s_private_window_aliases, {}, "Open a new private window"sv },
    { "settings"sv, {}, {}, "Open the settings"sv },
    { "downloads"sv, {}, {}, "Open the downloads"sv },
    { "extensions"sv, {}, {}, "Open the extensions"sv },
    { "history"sv, {}, {}, "Open the history"sv },
    { "bookmarks"sv, {}, {}, "Open the bookmarks"sv },
    { "bookmark"sv, s_bookmark_aliases, {}, "Add or remove a bookmark for this page"sv },
    { "bookmark-all"sv, s_bookmark_all_aliases, {}, "Bookmark all the open tabs"sv },
    { "bookmark-bar"sv, s_bookmark_bar_aliases, {}, "Show or hide the bookmarks bar"sv },
    { "clear-data"sv, s_clear_data_aliases, {}, "Open the clear browsing data settings"sv },
    { "view-source"sv, s_view_source_aliases, {}, "View the page source"sv },
    { "devtools"sv, s_devtools_aliases, {}, "Enable or disable DevTools"sv },
    { "task-manager"sv, s_task_manager_aliases, {}, "Open the task manager"sv },
    { "report-issue"sv, s_report_issue_aliases, {}, "Report an issue with this website"sv },
    { "sidebar"sv, {}, {}, "Show or hide the sidebar"sv },
    { "layout"sv, {}, s_layout_vim, "Switch the layout: top, side, sidebar or vim"sv, Argument::Layout },
    { "statusbar"sv, {}, s_status_bar_vim, "Show or hide the status bar"sv },
    { "help"sv, s_help_aliases, s_help_vim, "List the vim keys"sv, Argument::Binding },
    { "quit-browser"sv, s_quit_aliases, {}, "Quit the browser"sv },
    { "echo"sv, {}, s_echo_vim, "Show a note in the status bar"sv, Argument::Text, false },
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

// NB: Settings::browsing_behavior() asks the WebView::Application, which only the Hub has, so the setting is read from
//     the settings as they are saved.
bool vim_keys_enabled()
{
    auto json = Application::settings().serialize_json();
    if (!json.is_object())
        return true;
    auto browsing_behavior = json.as_object().get_object("browsingBehavior"sv);
    if (!browsing_behavior.has_value())
        return true;
    return browsing_behavior->get_bool("enableVimKeys"sv).value_or(true);
}

// NB: The Hub reads the same vimrc for the pages, at the same times: once, and again for "gr", which it passes on.
static Optional<WebView::VimConfig> s_vim_config;

WebView::VimConfig const& current_vim_config()
{
    if (!s_vim_config.has_value())
        reload_vim_config();
    return *s_vim_config;
}

void reload_vim_config()
{
    auto text = WebView::VimConfig::read_user_config();
    s_vim_config = WebView::VimConfig::parse(text.is_error() ? StringView {} : text.value().bytes_as_string_view());
}

Vector<String> vim_keys_for_command(BrowserCommand const& command)
{
    Vector<String> keys;
    for (auto const& mapping : current_vim_config().mappings) {
        if (find_browser_command(mapping.value.command) == &command && mapping.value.argument.is_empty())
            keys.append(mapping.key);
    }
    quick_sort(keys, [](auto const& a, auto const& b) {
        if (a.bytes().size() != b.bytes().size())
            return a.bytes().size() < b.bytes().size();
        return a.bytes_as_string_view() < b.bytes_as_string_view();
    });
    return keys;
}

String describe_vim_binding(WebView::VimBinding const& binding)
{
    if (auto const* engine_command = WebView::find_vim_engine_command(binding.command))
        return MUST(String::from_utf8(engine_command->description));
    if (auto const* command = find_browser_command(binding.command)) {
        if (command->name == "reload"sv && binding.argument == "hard"sv)
            return "Reload the page without the cache"_string;
        return MUST(String::from_utf8(command->description));
    }
    return binding.command;
}

ResolvedLocation resolve_location(String input, Optional<WebView::OmniboxDestinationKind> destination_kind)
{
    if (!destination_kind.has_value()) {
        destination_kind = WebView::classify_user_input(input).classification != WebView::UserInputClassification::Search
            ? WebView::OmniboxDestinationKind::URL
            : WebView::OmniboxDestinationKind::Search;
    }
    auto url = WebView::url_for_omnibox_destination(input, *destination_kind, Application::settings().search_engine_settings().engine, WebView::AppendTLD::No);
    return { .input = move(input), .url = move(url), .destination_kind = *destination_kind };
}

// A tab named by its number from 1, or by text in its title or address.
static Optional<int> find_tab_index(BrowserWindow& window, StringView argument)
{
    auto text = argument.trim_whitespace();
    if (text.is_empty())
        return {};
    if (auto number = text.to_number<int>(); number.has_value()) {
        if (*number >= 1 && *number <= window.tab_count())
            return *number - 1;
        return {};
    }
    auto needle = qstring_from_ak_string(text);
    for (int i = 0; i < window.tab_count(); ++i) {
        auto* tab = window.tab_at(i);
        if (!tab)
            continue;
        if (tab->title().contains(needle, Qt::CaseInsensitive))
            return i;
        if (qstring_from_ak_string(tab->url().serialize()).contains(needle, Qt::CaseInsensitive))
            return i;
    }
    return {};
}

static Optional<u32> find_container_id(StringView text)
{
    auto argument = text.trim_whitespace();
    if (argument.is_empty())
        return {};
    if (auto id = argument.to_number<u32>(); id.has_value() && Containers::the().find(*id))
        return *id;

    auto needle = qstring_from_ak_string(argument);
    Optional<u32> match;
    for (auto const& container : Containers::the().all()) {
        auto name = qstring_from_ak_string(container.name);
        if (name.compare(needle, Qt::CaseInsensitive) == 0)
            return container.id;
        if (name.contains(needle, Qt::CaseInsensitive)) {
            if (match.has_value())
                return {};
            match = container.id;
        }
    }
    return match;
}

bool run_browser_command(Tab& tab, StringView name, String const& argument, u32 count, Optional<WebView::OmniboxDestinationKind> destination_kind)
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
    auto open_command_line = [&](QString const& text) {
        if (window)
            window->tab_widget().status_bar().open_command_line(text);
    };
    auto show_message = [&](QString const& message) {
        if (window)
            window->tab_widget().status_bar().show_message(message);
    };
    auto current_url = [&] {
        return qstring_from_ak_string(tab.url().serialize());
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
    auto toggle_appearance = [](bool WebView::Appearance::* member) {
        auto appearance = Application::settings().appearance();
        appearance.*member = !(appearance.*member);
        Application::settings().set_appearance(appearance);
    };

    auto const& command_name = command->name;

    if (command_name == "open"sv || command_name == "tabopen"sv) {
        auto in_new_tab = command_name == "tabopen"sv;
        if (argument.bytes_as_string_view().trim_whitespace().is_empty()) {
            open_command_line(in_new_tab ? QStringLiteral("tabopen ") : QStringLiteral("open "));
            return true;
        }
        auto location = resolve_location(MUST(String::from_utf8(argument.bytes_as_string_view().trim_whitespace())), destination_kind);
        if (!in_new_tab) {
            tab.open_user_input(move(location.input), move(location.url), location.destination_kind);
        } else if (window) {
            auto& new_tab = window->create_new_tab(Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
            new_tab.open_user_input(move(location.input), move(location.url), location.destination_kind);
        }
    } else if (command_name == "edit-url"sv) {
        open_command_line(QStringLiteral("open ") + current_url());
    } else if (command_name == "edit-url-in-new-tab"sv) {
        open_command_line(QStringLiteral("tabopen ") + current_url());
    } else if (command_name == "tab"sv) {
        if (argument.is_empty()) {
            open_command_line(QStringLiteral("tab "));
            return true;
        }
        if (window) {
            if (auto index = find_tab_index(*window, argument); index.has_value())
                activate_tab(*index);
        }
    } else if (command_name == "command-line"sv) {
        open_command_line({});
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
    } else if (command_name == "home"sv) {
        trigger(application.navigate_home_action());
    } else if (command_name == "reload"sv) {
        trigger(argument == "hard"sv ? application.reload_bypassing_cache_action() : application.reload_action());
    } else if (command_name == "reload-hard"sv) {
        trigger(application.reload_bypassing_cache_action());
    } else if (command_name == "stop"sv) {
        if (tab.view().is_loading())
            tab.view().stop_loading();
    } else if (command_name == "new-tab"sv) {
        trigger(application.new_tab_action());
    } else if (command_name == "container-tab"sv) {
        if (!window)
            return true;
        if (window->is_private() == WebView::IsPrivate::Yes) {
            show_message(QStringLiteral("Containers are not available in private windows"));
            return true;
        }
        if (argument.bytes_as_string_view().trim_whitespace().is_empty()) {
            open_command_line(QStringLiteral("container-tab "));
            return true;
        }
        auto container_id = find_container_id(argument.bytes_as_string_view());
        if (!container_id.has_value()) {
            show_message(qformatted("No container named '{}'", qstring_from_ak_string(argument.bytes_as_string_view().trim_whitespace())));
            return true;
        }
        window->open_new_tab(BrowserWindow::TabLocation::after_current_tab(), false, *container_id);
    } else if (command_name == "containers"sv) {
        if (window && window->is_private() == WebView::IsPrivate::Yes)
            show_message(QStringLiteral("Containers are not available in private windows"));
        else
            application.show_containers_dialog(window);
    } else if (command_name == "close"sv) {
        if (window)
            window->request_to_close_tab(window->tab_index(&tab));
    } else if (command_name == "close-window"sv) {
        trigger(application.close_current_window_action());
    } else if (command_name == "open-file"sv) {
        trigger(application.open_file_action());
    } else if (command_name == "search-tabs"sv) {
        trigger(application.search_tabs_action());
    } else if (command_name == "restore"sv) {
        repeat([&] { trigger(application.reopen_recently_closed_tab_action()); });
    } else if (command_name == "next-tab"sv) {
        if (window)
            repeat([&] { window->open_next_tab(); });
    } else if (command_name == "previous-tab"sv) {
        if (window)
            repeat([&] { window->open_previous_tab(); });
    } else if (command_name == "first-tab"sv) {
        activate_tab(0);
    } else if (command_name == "last-tab"sv) {
        if (window)
            activate_tab(window->tab_count() - 1);
    } else if (command_name == "duplicate"sv) {
        if (window)
            window->duplicate_tab(tab);
    } else if (command_name == "reopen-in-container"sv) {
        if (!window)
            return true;
        if (window->is_private() == WebView::IsPrivate::Yes) {
            show_message(QStringLiteral("Containers are not available in private windows"));
            return true;
        }
        if (argument.bytes_as_string_view().trim_whitespace().is_empty()) {
            open_command_line(QStringLiteral("reopen-in-container "));
            return true;
        }
        auto container_id = find_container_id(argument.bytes_as_string_view());
        if (!container_id.has_value()) {
            show_message(qformatted("No container named '{}'", qstring_from_ak_string(argument.bytes_as_string_view().trim_whitespace())));
            return true;
        }
        window->new_tab_in_picked_container(tab.url(), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), *container_id);
    } else if (command_name == "move-tab-left"sv) {
        move_tab(-static_cast<int>(min(count, 100u)));
    } else if (command_name == "move-tab-right"sv) {
        move_tab(static_cast<int>(min(count, 100u)));
    } else if (command_name == "pin"sv) {
        if (window) {
            if (tab.is_pinned())
                window->unpin_tab(tab);
            else
                window->pin_tab(tab);
        }
    } else if (command_name == "mute"sv) {
        if (tab.is_loaded())
            tab.view().toggle_page_mute_state();
    } else if (command_name == "unload"sv) {
        if (window)
            window->unload_tab(tab);
    } else if (command_name == "close-other-tabs"sv) {
        if (window) {
            auto current_index = window->tab_index(&tab);
            for (int i = window->tab_count() - 1; i >= 0; --i) {
                if (i == current_index)
                    continue;
                auto* other_tab = window->tab_at(i);
                if (other_tab && !other_tab->is_pinned())
                    window->request_to_close_tab(i);
            }
        }
    } else if (command_name == "close-following-tabs"sv) {
        if (window) {
            auto current_index = window->tab_index(&tab);
            if (current_index >= 0) {
                for (int i = window->tab_count() - 1; i > current_index; --i) {
                    auto* other_tab = window->tab_at(i);
                    if (other_tab && !other_tab->is_pinned())
                        window->request_to_close_tab(i);
                }
            }
        }
    } else if (command_name == "move-to-new-window"sv) {
        if (window && window->tab_count() > 1) {
            if (auto index = window->tab_index(&tab); index >= 0)
                window->detach_tab_to_new_window(index, window->mapToGlobal(QPoint(window->width() / 4, window->height() / 4)));
        }
    } else if (command_name == "copy-url"sv) {
        application.set_clipboard_text(tab.url().serialize());
    } else if (command_name == "copy-text"sv) {
        application.set_clipboard_text(argument);
    } else if (command_name == "find"sv) {
        // NB: In the vim layout, the bar finds in the page, as vim's / does.
        if (window && window->tab_widget().is_vim_layout())
            window->tab_widget().status_bar().open_search();
        else
            trigger(application.find_in_page_action());
    } else if (command_name == "nohlsearch"sv) {
        if (window && !window->tab_widget().status_bar().clear_search())
            tab.view().find_in_page_end();
    } else if (command_name == "find-next"sv) {
        if (window && window->tab_widget().is_vim_layout() && window->tab_widget().status_bar().has_search())
            repeat([&] { tab.view().find_in_page_next_match(); });
        else
            repeat([&] { tab.find_next(); });
    } else if (command_name == "find-previous"sv) {
        if (window && window->tab_widget().is_vim_layout() && window->tab_widget().status_bar().has_search())
            repeat([&] { tab.view().find_in_page_previous_match(); });
        else
            repeat([&] { tab.find_previous(); });
    } else if (command_name == "zoom-in"sv) {
        repeat([&] { trigger(application.zoom_in_action()); });
    } else if (command_name == "zoom-out"sv) {
        repeat([&] { trigger(application.zoom_out_action()); });
    } else if (command_name == "zoom-reset"sv) {
        trigger(application.reset_zoom_action());
    } else if (command_name == "new-window"sv) {
        trigger(application.new_window_action());
    } else if (command_name == "private-window"sv) {
        trigger(application.new_private_window_action());
    } else if (command_name == "settings"sv) {
        trigger(application.open_settings_action());
    } else if (command_name == "downloads"sv) {
        trigger(application.open_downloads_action());
    } else if (command_name == "extensions"sv) {
        trigger(application.open_extensions_action());
    } else if (command_name == "history"sv) {
        if (window)
            window->new_tab_from_url(URL::about_history(), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
    } else if (command_name == "bookmarks"sv) {
        if (window)
            window->new_tab_from_url(URL::about_bookmarks(), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
    } else if (command_name == "bookmark"sv) {
        trigger(Application::bookmarks().toggle_bookmark_action());
    } else if (command_name == "bookmark-all"sv) {
        trigger(Application::bookmarks().bookmark_all_tabs_action());
    } else if (command_name == "bookmark-bar"sv) {
        trigger(Application::bookmarks().toggle_bookmark_bar_action());
    } else if (command_name == "clear-data"sv) {
        trigger(application.clear_browsing_data_action());
    } else if (command_name == "view-source"sv) {
        trigger(application.view_source_action());
    } else if (command_name == "devtools"sv) {
        trigger(application.toggle_devtools_action());
    } else if (command_name == "task-manager"sv) {
        trigger(application.open_task_manager_action());
    } else if (command_name == "report-issue"sv) {
        trigger(application.report_website_issue_action());
    } else if (command_name == "sidebar"sv) {
        if (window)
            window->toggle_sidebar();
    } else if (command_name == "layout"sv) {
        auto layout = argument.bytes_as_string_view().trim_whitespace();
        auto tab_settings = Application::settings().tab_settings();
        if (layout == "top"sv) {
            tab_settings.vim_layout = false;
            tab_settings.vertical_tabs_enabled = false;
        } else if (layout == "side"sv) {
            tab_settings.vim_layout = false;
            tab_settings.vertical_tabs_enabled = true;
            tab_settings.everything_in_sidebar = false;
        } else if (layout == "sidebar"sv) {
            tab_settings.vim_layout = false;
            tab_settings.vertical_tabs_enabled = true;
            tab_settings.everything_in_sidebar = true;
        } else if (layout == "vim"sv) {
            tab_settings.vim_layout = true;
            tab_settings.vertical_tabs_enabled = false;
        } else {
            open_command_line(QStringLiteral("layout "));
            return true;
        }
        Application::settings().set_tab_settings(tab_settings);
    } else if (command_name == "statusbar"sv) {
        toggle_appearance(&WebView::Appearance::show_status_bar);
    } else if (command_name == "help"sv) {
        open_command_line(QStringLiteral("help ") + qstring_from_ak_string(argument));
    } else if (command_name == "echo"sv) {
        if (window)
            window->tab_widget().status_bar().show_message(qstring_from_ak_string(argument));
    } else if (command_name == "quit-browser"sv) {
        trigger(application.quit_action());
    } else {
        VERIFY_NOT_REACHED();
    }
    return true;
}

}
