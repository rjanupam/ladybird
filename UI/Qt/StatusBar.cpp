/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebView/Autocomplete.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserCommands.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ElidedLabel.h>
#include <UI/Qt/StatusBar.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/SuggestionProvider.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>

#include <QAction>
#include <QApplication>
#include <QFocusEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>

namespace Ladybird {

static constexpr int BAR_HEIGHT = 24;
static constexpr int BAR_HORIZONTAL_MARGIN = 6;
static constexpr int COMPLETION_ROW_HEIGHT = 24;
static constexpr int MAX_VISIBLE_COMPLETIONS = 10;
static constexpr size_t MAX_LOCATION_COMPLETIONS = 10;
static constexpr size_t MAX_HISTORY = 100;

static constexpr int COMPLETION_DETAIL_ROLE = Qt::UserRole + 1;

// The title of a row on the left, and what it stands for, muted, after it.
class CompletionDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    virtual void paint(QPainter* painter, QStyleOptionViewItem const& option, QModelIndex const& index) const override
    {
        auto const& panel = Theme::panel();
        painter->save();
        if (option.state & QStyle::State_Selected)
            painter->fillRect(option.rect, Theme::selected_row());

        auto rect = option.rect.adjusted(10, 0, -10, 0);
        auto title = index.data(Qt::DisplayRole).toString();
        auto detail = index.data(COMPLETION_DETAIL_ROLE).toString();

        QFontMetrics metrics { option.font };
        auto title_width = min(metrics.horizontalAdvance(title), rect.width() / 2);
        painter->setFont(option.font);
        painter->setPen(panel.text);
        painter->drawText(QRect(rect.left(), rect.top(), title_width, rect.height()), Qt::AlignVCenter | Qt::AlignLeft,
            metrics.elidedText(title, Qt::ElideRight, title_width));

        auto detail_left = rect.left() + title_width + 16;
        auto detail_rect = QRect(detail_left, rect.top(), max(0, rect.right() - detail_left), rect.height());
        painter->setPen(panel.muted);
        painter->drawText(detail_rect, Qt::AlignVCenter | Qt::AlignLeft, metrics.elidedText(detail, Qt::ElideMiddle, detail_rect.width()));
        painter->restore();
    }

    virtual QSize sizeHint(QStyleOptionViewItem const& option, QModelIndex const& index) const override
    {
        return { QStyledItemDelegate::sizeHint(option, index).width(), COMPLETION_ROW_HEIGHT };
    }
};

static QLabel* make_label(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    return label;
}

StatusBar::StatusBar(TabWidget& tab_widget, QWidget* parent)
    : QWidget(parent)
    , WebView::SettingsObserver(Application::settings())
    , m_tab_widget(tab_widget)
{
    read_vim_keys_setting();

    setObjectName("LadybirdStatusBar");
    setFixedHeight(BAR_HEIGHT);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 1, 0, 0);
    layout->setSpacing(0);

    m_status_row = new QWidget(this);
    auto* status_layout = new QHBoxLayout(m_status_row);
    status_layout->setContentsMargins(0, 0, BAR_HORIZONTAL_MARGIN, 0);
    status_layout->setSpacing(10);

    m_mode_label = make_label(m_status_row);
    m_mode_label->setAlignment(Qt::AlignCenter);
    m_mode_label->setContentsMargins(8, 0, 8, 0);
    m_mode_label->setAutoFillBackground(true);
    status_layout->addWidget(m_mode_label);

    m_message_label = new ElidedLabel({}, Qt::ElideMiddle, m_status_row);
    m_message_label->setTextFormat(Qt::PlainText);
    m_message_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_layout->addWidget(m_message_label, 1);

    m_keys_label = make_label(m_status_row);
    m_loading_label = make_label(m_status_row);
    m_zoom_label = make_label(m_status_row);
    m_tabs_label = make_label(m_status_row);
    status_layout->addWidget(m_keys_label);
    status_layout->addWidget(m_loading_label);
    status_layout->addWidget(m_zoom_label);
    status_layout->addWidget(m_tabs_label);
    layout->addWidget(m_status_row, 1);

    m_command_row = new QWidget(this);
    auto* command_layout = new QHBoxLayout(m_command_row);
    command_layout->setContentsMargins(BAR_HORIZONTAL_MARGIN, 0, BAR_HORIZONTAL_MARGIN, 0);
    command_layout->setSpacing(2);
    m_prompt_label = make_label(m_command_row);
    m_prompt_label->setText(":");
    command_layout->addWidget(m_prompt_label);
    m_command_line = new QLineEdit(m_command_row);
    m_command_line->setObjectName("LadybirdStatusBarCommandLine");
    m_command_line->setFrame(false);
    m_command_line->setAccessibleName("Command line");
    m_command_line->installEventFilter(this);
    command_layout->addWidget(m_command_line, 1);
    m_command_row->hide();
    layout->addWidget(m_command_row, 1);

    connect(m_command_line, &QLineEdit::textEdited, this, [this] {
        m_typed_text = m_command_line->text();
        m_history_index = {};
        update_completions();
    });

    // NB: The list lies over the page, so it is a child of the window's chrome rather than of the bar. It takes no
    //     focus, so the command line keeps the keys while the list is clicked.
    m_completion_list = new QListWidget(&m_tab_widget);
    m_completion_list->setObjectName("LadybirdStatusBarCompletions");
    m_completion_list->setFocusPolicy(Qt::NoFocus);
    m_completion_list->setFrameShape(QFrame::NoFrame);
    m_completion_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_completion_list->setUniformItemSizes(true);
    m_completion_list->setItemDelegate(new CompletionDelegate(m_completion_list));
    m_completion_list->hide();
    connect(m_completion_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        auto row = m_completion_list->row(item);
        if (row < 0 || static_cast<size_t>(row) >= m_completions.size())
            return;
        m_selected_completion = row;
        m_command_line->setText(m_completions[row].text);
        run_command_line();
    });

    m_message_timer = new QTimer(this);
    m_message_timer->setSingleShot(true);
    m_message_timer->setInterval(3000);
    connect(m_message_timer, &QTimer::timeout, this, [this] {
        m_message = {};
        update_status();
    });

    connect(m_tab_widget.tab_bar(), &QTabBar::tabMoved, this, [this] { update_status(); });
    connect(&SystemAppearance::the(), &SystemAppearance::interface_appearance_changed, this, [this] { update_style(); });

    update_style();
    update_visibility(true);
    update_status();
}

StatusBar::~StatusBar()
{
    set_suggestions_over_page(false);
}

void StatusBar::set_tab(Tab* tab)
{
    if (m_tab == tab)
        return;

    if (m_command_line_open)
        close_command_line();

    for (auto const& connection : m_tab_connections)
        disconnect(connection);
    m_tab_connections.clear();

    m_tab = tab;
    if (m_tab && m_tab->is_loaded()) {
        auto update = [this] { update_status(); };
        auto* current_tab = m_tab.data();
        m_tab_connections.append(connect(current_tab, &Tab::hovered_link_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::vim_status_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::loading_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::url_changed, this, update));
        m_tab_connections.append(connect(&m_tab->view().reset_zoom_action(), &QAction::changed, this, update));
    }
    update_status();
}

void StatusBar::update_visibility(bool chrome_visible)
{
    m_chrome_visible = chrome_visible;
    auto show = chrome_visible && (Application::settings().appearance().show_status_bar || m_command_line_open);
    if (show == !isHidden())
        return;
    setVisible(show);
    // NB: The page may have kept the hovered link to itself while the bar showed it.
    if (m_tab && m_tab->is_loaded())
        m_tab->update_hover_label();
}

// NB: Settings::browsing_behavior() asks the WebView::Application, which only the Hub has, so the setting is read from
//     the settings as they are saved.
void StatusBar::read_vim_keys_setting()
{
    auto json = Application::settings().serialize_json();
    if (!json.is_object())
        return;
    auto browsing_behavior = json.as_object().get_object("browsingBehavior"sv);
    if (!browsing_behavior.has_value())
        return;
    if (auto enabled = browsing_behavior->get_bool("enableVimKeys"sv); enabled.has_value())
        m_vim_keys_enabled = *enabled;
}

void StatusBar::browsing_behavior_changed()
{
    read_vim_keys_setting();
    update_status();
}

void StatusBar::tabs_changed()
{
    // NB: The tab bar counts the tab once the change is done.
    QTimer::singleShot(0, this, [this] { update_status(); });
}

bool StatusBar::shows_hovered_links() const
{
    return isVisible();
}

void StatusBar::show_message(QString const& message)
{
    m_message = message;
    m_message_timer->start();
    update_status();
}

static QString mode_text(WebView::VimKeysMode mode)
{
    switch (mode) {
    case WebView::VimKeysMode::Off:
    case WebView::VimKeysMode::Normal:
        return QStringLiteral("NORMAL");
    case WebView::VimKeysMode::Insert:
        return QStringLiteral("INSERT");
    case WebView::VimKeysMode::PassNextKey:
        return QStringLiteral("PASS");
    case WebView::VimKeysMode::Hints:
        return QStringLiteral("HINTS");
    }
    VERIFY_NOT_REACHED();
}

// Each mode has a color of its own, so the mode shows at a glance.
static QColor mode_color(WebView::VimKeysMode mode)
{
    switch (mode) {
    case WebView::VimKeysMode::Insert:
        return QColor(0x2e, 0x9d, 0x5a);
    case WebView::VimKeysMode::Hints:
        return QColor(0xc9, 0x7c, 0x12);
    case WebView::VimKeysMode::PassNextKey:
        return QColor(0x8e, 0x5c, 0xd6);
    case WebView::VimKeysMode::Off:
    case WebView::VimKeysMode::Normal:
        return Theme::accent_fill();
    }
    VERIFY_NOT_REACHED();
}

void StatusBar::update_status()
{
    auto const& chrome = Theme::chrome(*this);

    auto* tab = m_tab && m_tab->is_loaded() ? m_tab.data() : nullptr;
    auto* window = tab ? tab->browser_window() : nullptr;

    // The mode
    auto vim_keys_enabled = m_vim_keys_enabled;
    auto mode = tab ? tab->vim_mode() : WebView::VimKeysMode::Normal;
    if (!vim_keys_enabled || mode == WebView::VimKeysMode::Off) {
        m_mode_label->hide();
    } else {
        m_mode_label->setText(mode_text(mode));
        auto palette = m_mode_label->palette();
        palette.setColor(QPalette::Window, mode_color(mode));
        palette.setColor(QPalette::WindowText, Qt::white);
        m_mode_label->setPalette(palette);
        m_mode_label->show();
    }

    // The count and keys typed toward a command
    auto keys = tab ? tab->vim_keys() : QString {};
    if (tab && tab->vim_count() != 0)
        keys.prepend(QString::number(tab->vim_count()));
    m_keys_label->setText(keys);
    m_keys_label->setVisible(!keys.isEmpty());

    // A note, the hovered link, or the page's address
    auto message_palette = m_message_label->palette();
    if (!m_message.isEmpty()) {
        m_message_label->setText(m_message);
        message_palette.setColor(QPalette::WindowText, chrome.warning);
    } else if (tab && !tab->hovered_link().isEmpty()) {
        m_message_label->setText(tab->hovered_link());
        message_palette.setColor(QPalette::WindowText, chrome.text);
    } else if (tab && !tab->url_is_hidden()) {
        m_message_label->setText(qstring_from_ak_string(tab->url().serialize()));
        message_palette.setColor(QPalette::WindowText, chrome.muted);
    } else {
        m_message_label->setText({});
    }
    m_message_label->setPalette(message_palette);
    m_message_label->setToolTip(m_message_label->text());
    m_message_label->update();

    m_loading_label->setText("Loading…");
    m_loading_label->setVisible(tab && tab->is_loading());

    auto* zoom_action = tab ? &tab->view().reset_zoom_action() : nullptr;
    m_zoom_label->setText(zoom_action ? zoom_action->text() : QString {});
    m_zoom_label->setVisible(zoom_action && zoom_action->isVisible());

    if (window) {
        auto index = window->tab_index(tab);
        m_tabs_label->setText(QStringLiteral("[%1/%2]").arg(index + 1).arg(window->tab_count()));
        m_tabs_label->setVisible(index >= 0);
    } else {
        m_tabs_label->hide();
    }
}

void StatusBar::update_style()
{
    auto const& chrome = Theme::chrome(*this);

    auto bar_font = QApplication::font();
    if (bar_font.pointSizeF() > 0)
        bar_font.setPointSizeF(max(7.0, bar_font.pointSizeF() - 1));
    setFont(bar_font);

    auto mode_font = bar_font;
    mode_font.setBold(true);
    m_mode_label->setFont(mode_font);
    m_keys_label->setFont(mode_font);
    m_prompt_label->setFont(mode_font);

    for (auto* label : { m_loading_label, m_zoom_label, m_tabs_label, m_prompt_label }) {
        auto palette = label->palette();
        palette.setColor(QPalette::WindowText, label == m_prompt_label ? chrome.text : chrome.muted);
        label->setPalette(palette);
    }
    auto keys_palette = m_keys_label->palette();
    keys_palette.setColor(QPalette::WindowText, Theme::accent());
    m_keys_label->setPalette(keys_palette);

    auto line_palette = m_command_line->palette();
    line_palette.setColor(QPalette::Base, chrome.toolbar);
    line_palette.setColor(QPalette::Text, chrome.text);
    m_command_line->setPalette(line_palette);
    m_command_line->setFont(bar_font);

    auto const& panel = Theme::panel();
    m_completion_list->setStyleSheet(qformatted("QListWidget#LadybirdStatusBarCompletions {{ background: {}; border: 1px solid {}; border-bottom: none; }}",
        panel.surface.name(), panel.edge.name()));
    m_completion_list->setFont(QApplication::font());

    update_status();
    update();
}

void StatusBar::paintEvent(QPaintEvent*)
{
    auto const& chrome = Theme::chrome(*this);
    QPainter painter(this);
    painter.fillRect(rect(), chrome.toolbar);
    painter.fillRect(QRect(0, 0, width(), 1), chrome.divider);
}

void StatusBar::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        update_style();
}

void StatusBar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    position_completions();
}

void StatusBar::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    position_completions();
}

// Command line

void StatusBar::open_command_line(QString const& text)
{
    m_command_line_open = true;
    update_visibility(m_chrome_visible);
    // NB: Without its chrome, as in full screen, the window has no room for the bar.
    if (!isVisible()) {
        m_command_line_open = false;
        return;
    }

    m_status_row->hide();
    m_command_row->show();
    m_command_line->setText(text);
    m_typed_text = text;
    m_history_index = {};

    // The argument, such as the address that "open" starts with, is selected, so typing replaces it.
    auto space = text.indexOf(' ');
    if (space >= 0 && space + 1 < text.size())
        m_command_line->setSelection(space + 1, text.size() - space - 1);
    else
        m_command_line->setCursorPosition(text.size());

    m_command_line->setFocus(Qt::ShortcutFocusReason);
    update_completions();
}

void StatusBar::close_command_line()
{
    if (!m_command_line_open)
        return;
    m_command_line_open = false;
    if (m_suggestion_provider)
        m_suggestion_provider->cancel();
    ++m_suggestion_query_id;
    hide_completions();
    m_command_row->hide();
    m_status_row->show();

    auto had_focus = m_command_line->hasFocus();
    m_command_line->clear();
    update_visibility(m_chrome_visible);
    if (had_focus && m_tab && m_tab->is_loaded())
        m_tab->view().setFocus();
    update_status();
}

bool StatusBar::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_command_line)
        return QWidget::eventFilter(watched, event);

    if (event->type() == QEvent::FocusOut) {
        // NB: The command line stays open while the window is in the background, so it is there when the window comes
        //     back.
        auto reason = static_cast<QFocusEvent*>(event)->reason();
        if (m_command_line_open && reason != Qt::ActiveWindowFocusReason && reason != Qt::PopupFocusReason)
            QTimer::singleShot(0, this, [this] {
                if (!m_command_line->hasFocus())
                    close_command_line();
            });
        return false;
    }

    if (event->type() == QEvent::ShortcutOverride) {
        // NB: The command line takes the keys it handles before any window shortcut can.
        auto key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Escape || key == Qt::Key_Tab || key == Qt::Key_Backtab) {
            event->accept();
            return true;
        }
        return false;
    }

    if (event->type() != QEvent::KeyPress)
        return false;

    auto* key_event = static_cast<QKeyEvent*>(event);
    switch (key_event->key()) {
    case Qt::Key_Escape:
        close_command_line();
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        run_command_line();
        return true;
    case Qt::Key_Tab:
        select_completion(+1);
        return true;
    case Qt::Key_Backtab:
        select_completion(-1);
        return true;
    case Qt::Key_Down:
        if (m_completions.is_empty())
            step_through_history(+1);
        else
            select_completion(+1);
        return true;
    case Qt::Key_Up:
        if (m_completions.is_empty())
            step_through_history(-1);
        else
            select_completion(-1);
        return true;
    case Qt::Key_Backspace:
        // NB: Deleting the last character leaves the command line, as in vim.
        if (m_command_line->text().isEmpty()) {
            close_command_line();
            return true;
        }
        return false;
    default:
        return false;
    }
}

void StatusBar::update_completions()
{
    m_selected_completion = {};
    ++m_suggestion_query_id;
    if (m_suggestion_provider)
        m_suggestion_provider->cancel();

    auto text = m_typed_text;
    auto trimmed = text.trimmed();
    auto space = text.indexOf(' ');

    // Before a space, the commands are completed.
    if (space < 0) {
        Vector<Completion> completions;
        auto typed = trimmed.toLower();
        auto matches = [&](StringView name) { return qstring_from_ak_string(name).startsWith(typed); };
        for (auto const& command : browser_commands()) {
            if (!command.is_listed)
                continue;
            bool is_match = typed.isEmpty() || matches(command.name);
            for (auto alias : command.aliases)
                is_match = is_match || matches(alias);
            if (!is_match)
                continue;
            auto title = qstring_from_ak_string(command.name);
            QStringList aliases;
            for (auto alias : command.aliases)
                aliases.append(qstring_from_ak_string(alias));
            auto detail = qstring_from_ak_string(command.description);
            if (!aliases.isEmpty())
                detail = qformatted("{}  ({})", detail, aliases.join(QStringLiteral(", ")));
            completions.append({ .title = title, .detail = detail, .text = title + ' ', .destination_kind = {} });
        }
        show_completions(AK::move(completions));
        return;
    }

    auto command_text = text.left(space).trimmed();
    auto argument = text.mid(space + 1);
    auto command_name = ak_string_from_qstring(command_text);
    auto const* command = find_browser_command(command_name);
    if (!command) {
        hide_completions();
        return;
    }

    switch (command->argument) {
    case BrowserCommand::Argument::Location: {
        if (argument.trimmed().isEmpty()) {
            hide_completions();
            return;
        }
        if (!m_suggestion_provider) {
            auto is_private = m_tab && m_tab->browser_window() ? m_tab->browser_window()->is_private() : WebView::IsPrivate::No;
            m_suggestion_provider = make<SuggestionProvider>(is_private);
        }
        auto query_id = m_suggestion_query_id;
        m_suggestion_provider->on_suggestions = [this, query_id, command_text](WebView::AutocompleteQueryID id, Vector<WebView::AutocompleteSuggestion> suggestions, WebView::AutocompleteResultKind) {
            if (id != query_id || query_id != m_suggestion_query_id || !m_command_line_open)
                return;
            Vector<Completion> completions;
            for (auto const& suggestion : suggestions) {
                // NB: Choosing a search engine needs the address field's own popover.
                if (suggestion.source == WebView::AutocompleteSuggestionSource::ChooseSearchEngine)
                    continue;
                auto suggestion_text = qstring_from_ak_string(suggestion.text);
                auto is_search = suggestion.source == WebView::AutocompleteSuggestionSource::Search;
                Completion completion;
                completion.title = suggestion.title.has_value() && !suggestion.title->is_empty() ? qstring_from_ak_string(*suggestion.title) : suggestion_text;
                completion.detail = is_search ? QStringLiteral("Search") : suggestion_text;
                completion.text = command_text + ' ' + suggestion_text;
                completion.destination_kind = is_search ? WebView::OmniboxDestinationKind::Search : WebView::OmniboxDestinationKind::URL;
                completions.append(AK::move(completion));
            }
            show_completions(AK::move(completions));
        };
        m_suggestion_provider->query(query_id, ak_string_from_qstring(argument.trimmed()), MAX_LOCATION_COMPLETIONS);
        return;
    }
    case BrowserCommand::Argument::Tab: {
        auto* window = m_tab ? m_tab->browser_window() : nullptr;
        if (!window) {
            hide_completions();
            return;
        }
        auto needle = argument.trimmed();
        Vector<Completion> completions;
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab)
                continue;
            auto number = QString::number(i + 1);
            auto title = tab->title();
            auto url = qstring_from_ak_string(tab->url().serialize());
            if (!needle.isEmpty() && !number.startsWith(needle) && !title.contains(needle, Qt::CaseInsensitive) && !url.contains(needle, Qt::CaseInsensitive))
                continue;
            completions.append({ .title = qformatted("{}: {}", number, title), .detail = url, .text = command_text + ' ' + number, .destination_kind = {} });
        }
        show_completions(AK::move(completions));
        return;
    }
    case BrowserCommand::Argument::None:
    case BrowserCommand::Argument::Text:
        hide_completions();
        return;
    }
}

void StatusBar::show_completions(Vector<Completion> completions)
{
    m_completions = AK::move(completions);
    m_selected_completion = {};
    if (m_completions.is_empty()) {
        hide_completions();
        return;
    }

    m_completion_list->clear();
    for (auto const& completion : m_completions) {
        auto* item = new QListWidgetItem(completion.title, m_completion_list);
        item->setData(COMPLETION_DETAIL_ROLE, completion.detail);
    }
    position_completions();
    m_completion_list->show();
    m_completion_list->raise();
    set_suggestions_over_page(true);
}

void StatusBar::hide_completions()
{
    m_completions.clear();
    m_selected_completion = {};
    m_completion_list->clear();
    m_completion_list->hide();
    set_suggestions_over_page(false);
}

void StatusBar::position_completions()
{
    if (!m_completion_list || m_completions.is_empty())
        return;
    auto rows = min(static_cast<int>(m_completions.size()), MAX_VISIBLE_COMPLETIONS);
    auto height = rows * COMPLETION_ROW_HEIGHT + 2;
    auto top_left = mapTo(&m_tab_widget, QPoint(0, 0));
    m_completion_list->setGeometry(top_left.x(), top_left.y() - height, width(), height);
}

void StatusBar::select_completion(int offset)
{
    if (m_completions.is_empty())
        return;

    // NB: Stepping past either end comes back to the text as typed.
    auto count = static_cast<int>(m_completions.size());
    int index = m_selected_completion.has_value() ? static_cast<int>(*m_selected_completion) : -1;
    index += offset;
    if (index >= count)
        index = -1;
    else if (index < -1)
        index = count - 1;

    if (index < 0) {
        m_selected_completion = {};
        m_completion_list->clearSelection();
        m_completion_list->setCurrentRow(-1);
        m_command_line->setText(m_typed_text);
        return;
    }

    m_selected_completion = static_cast<size_t>(index);
    m_completion_list->setCurrentRow(index);
    m_completion_list->scrollToItem(m_completion_list->item(index));
    m_command_line->setText(m_completions[index].text);
}

void StatusBar::step_through_history(int offset)
{
    if (m_history.is_empty())
        return;
    auto count = static_cast<int>(m_history.size());
    int index = m_history_index.has_value() ? static_cast<int>(*m_history_index) : count;
    index = clamp(index + offset, 0, count);
    if (index == count) {
        m_history_index = {};
        m_command_line->setText(m_typed_text);
        return;
    }
    m_history_index = static_cast<size_t>(index);
    m_command_line->setText(m_history[index]);
}

void StatusBar::run_command_line()
{
    auto text = m_command_line->text().trimmed();

    Optional<WebView::OmniboxDestinationKind> destination_kind;
    if (m_selected_completion.has_value() && m_completions[*m_selected_completion].text.trimmed() == text)
        destination_kind = m_completions[*m_selected_completion].destination_kind;

    QPointer<Tab> tab = m_tab;
    close_command_line();
    if (text.isEmpty() || !tab || !tab->is_loaded())
        return;

    m_history.remove_all_matching([&](auto const& entry) { return entry == text; });
    m_history.append(text);
    if (m_history.size() > MAX_HISTORY)
        m_history.remove(0);

    auto space = text.indexOf(' ');
    auto name = space < 0 ? text : text.left(space);
    auto argument = space < 0 ? QString {} : text.mid(space + 1).trimmed();

    // A count may lead the command, as in "3 next-tab".
    u32 count = 1;
    if (auto number = name.toUInt(); number > 0 && !argument.isEmpty()) {
        count = number;
        auto rest_space = argument.indexOf(' ');
        name = rest_space < 0 ? argument : argument.left(rest_space);
        argument = rest_space < 0 ? QString {} : argument.mid(rest_space + 1).trimmed();
    }

    auto command_name = ak_string_from_qstring(name);
    if (!run_browser_command(*tab, command_name, ak_string_from_qstring(argument), count, destination_kind))
        show_message(qformatted("Not a command: {}", name));
}

void StatusBar::set_suggestions_over_page(bool over_page)
{
    // NB: Whatever presents the page above Qt's painting steps aside while the list lies over it.
    if (m_tab_with_suggestions_over_page && m_tab_with_suggestions_over_page->is_loaded() && (!over_page || m_tab_with_suggestions_over_page != m_tab)) {
        m_tab_with_suggestions_over_page->view().set_suggestions_over_page(false);
        m_tab_with_suggestions_over_page = nullptr;
    }
    if (over_page && m_tab && m_tab->is_loaded()) {
        m_tab->view().set_suggestions_over_page(true);
        m_tab_with_suggestions_over_page = m_tab;
    }
}

}
