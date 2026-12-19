/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/OwnPtr.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibWebView/OmniboxEngagement.h>
#include <LibWebView/Settings.h>

#include <QIcon>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QLineEdit;
class QTimer;
class QToolButton;

namespace Ladybird {

class CompletionPanel;
class ElidedLabel;
class StatusBarTabs;
class SuggestionProvider;
class Tab;
class TabWidget;

// A row of the list above the status bar: a completion of the command line, or a key that continues the keys typed.
struct StatusBarRow {
    QString title;
    QString detail;
    // Keys bound to it, shown at the end of the row.
    QStringList keys;
    QIcon icon;
    // The characters of the title and of the detail that match what was typed, which stand out.
    Vector<int> title_matches;
    Vector<int> detail_matches;
    // The command line's text once the row is chosen.
    QString text;
    // For a location, where it goes.
    Optional<WebView::OmniboxDestinationKind> destination_kind;
};

// A slim bar under the page, in the manner of vim's status line. It shows the vim mode of the current tab's page, the
// keys typed toward a command, the hovered link or the page's address, and whether the page loads, its zoom and its
// place among the tabs. It also holds a command line for the browser's commands, opened with ":" or "o", whose
// completions are listed above it, and lists the keys that may follow the keys typed so far.
class StatusBar final
    : public QWidget
    , public WebView::SettingsObserver {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    StatusBar(TabWidget&, QWidget* parent);
    virtual ~StatusBar() override;

    void set_tab(Tab*);
    // The bar shows while the settings ask for it and the window's chrome shows, which it doesn't in full screen. It also
    // shows while its command line is open.
    void update_visibility(bool chrome_visible);
    // A tab came or went, which changes the current tab's place among them.
    void tabs_changed();

    // Opens the command line with the text, as ":" does with none.
    void open_command_line(QString const& text);
    void close_command_line();
    bool is_command_line_open() const { return m_command_line_open; }

    // In the vim layout, / finds in the page from the bar, as vim's / does, rather than from the find bar.
    void open_search();
    // Whether a search made from the bar is in effect, which n and N step through.
    bool has_search() const { return !m_search_query.isEmpty(); }
    // Ends the search, and its highlights. Returns whether there was one.
    bool clear_search();

    // Whether the bar shows the link under the pointer, so the page need not. The vim layout leaves links to the page,
    // which shows them over its own bottom edge, above the bar.
    bool shows_hovered_links() const;

    // A note shown in place of the address for a moment, such as the area the vim keys now scroll.
    void show_message(QString const&);

    // In the vim layout, which has no toolbar, the parts of the bar that the popovers about the site, and the zoom
    // popover, stand on.
    QRect site_settings_anchor_rect() const;
    QRect zoom_anchor_rect() const;
    // For a popover with nothing on the bar to stand on, such as one of the toolbar's, which the vim layout hides.
    QRect end_of_bar_rect() const;

    // What the toolbar's downloads button shows. The vim layout hides the toolbar, so the bar has a button of its own,
    // at its far end, for the downloads popover to stand on.
    void set_downloads(bool has_downloads, Optional<double> active_progress, bool needs_attention, QString const& tooltip);

protected:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
    virtual void changeEvent(QEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;
    virtual void moveEvent(QMoveEvent*) override;
    virtual bool eventFilter(QObject*, QEvent*) override;

private:
    virtual void browsing_behavior_changed() override;
    void read_vim_keys_setting();

    enum class PanelContent : u8 {
        None,
        Completions,
        KeyHints,
    };

    void update_status();
    int room_for_tabs() const;
    void fit_tabs();
    void update_style();
    bool is_vim_layout() const;
    void update_completions();
    void update_key_hints();
    // Whether the rows' titles are keys, which are drawn as keys are.
    enum class TitlesAreKeys : u8 {
        No,
        Yes,
    };
    void show_rows(PanelContent, Vector<StatusBarRow>, QString header, QString footer, TitlesAreKeys = TitlesAreKeys::No);
    void hide_rows();
    void position_panel();
    void select_completion(int offset);
    void run_command_line();
    void set_suggestions_over_page(bool);

    TabWidget& m_tab_widget;
    QPointer<Tab> m_tab;
    QList<QMetaObject::Connection> m_tab_connections;
    bool m_chrome_visible { true };
    bool m_vim_keys_enabled { true };

    QWidget* m_status_row { nullptr };
    QLabel* m_mode_label { nullptr };
    QLabel* m_keys_label { nullptr };
    StatusBarTabs* m_tabs { nullptr };
    QWidget* m_address_row { nullptr };
    QHBoxLayout* m_address_layout { nullptr };
    QToolButton* m_security_button { nullptr };
    ElidedLabel* m_message_label { nullptr };
    QToolButton* m_find_button { nullptr };
    QLabel* m_loading_label { nullptr };
    QToolButton* m_zoom_button { nullptr };
    QLabel* m_tabs_label { nullptr };
    QToolButton* m_downloads_button { nullptr };
    bool m_has_downloads { false };
    Optional<double> m_active_download_progress;
    bool m_downloads_need_attention { false };
    QTimer* m_reposition_popovers_timer { nullptr };

    QWidget* m_command_row { nullptr };
    QLabel* m_prompt_label { nullptr };
    QLineEdit* m_command_line { nullptr };
    bool m_command_line_open { false };
    bool m_search_mode { false };
    QString m_search_query;

    CompletionPanel* m_panel { nullptr };
    PanelContent m_panel_content { PanelContent::None };
    Vector<StatusBarRow> m_rows;
    Optional<size_t> m_selected_row;
    // The text as the user typed it, which stepping back past the first completion returns to.
    QString m_typed_text;

    OwnPtr<SuggestionProvider> m_suggestion_provider;
    u64 m_suggestion_query_id { 0 };

    QString m_message;
    QTimer* m_message_timer { nullptr };
    QPointer<Tab> m_tab_with_suggestions_over_page;
    // The tab list takes its room from the rest of the bar, so it is laid out again when what it holds or its room
    // changes, rather than on every update of the address or a hovered link.
    bool m_tabs_need_fit { true };
    int m_last_fit_room { -1 };
    // The search is shown and stepped through by the bar only in the vim layout.
    bool m_was_vim_layout { false };
};

}
