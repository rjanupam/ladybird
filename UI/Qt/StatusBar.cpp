/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/AnyOf.h>
#include <AK/Function.h>
#include <AK/QuickSort.h>
#include <LibWebCommon/HTML/MuteState.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/TabIndicators.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserCommands.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ChromeLayout.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Containers.h>
#include <UI/Qt/ContainersDialog.h>
#include <UI/Qt/ElidedLabel.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/Menu.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/StatusBar.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/SuggestionProvider.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>
#include <UI/Qt/WindowToolbar.h>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QTextLayout>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>

namespace Ladybird {

static constexpr int BAR_HEIGHT = 24;
static constexpr int BAR_HORIZONTAL_MARGIN = 6;
static constexpr size_t MAX_LOCATION_COMPLETIONS = 10;

static constexpr int PANEL_RADIUS = 10;
static constexpr int PANEL_PADDING = 4;
static constexpr int PANEL_MAX_WIDTH = 860;
static constexpr int PANEL_HEADER_HEIGHT = 22;
static constexpr int PANEL_FOOTER_HEIGHT = 22;
static constexpr int PANEL_ROW_HEIGHT = 24;
static constexpr int PANEL_MAX_VISIBLE_ROWS = 10;
static constexpr int ROW_CORNER_RADIUS = 6;
static constexpr int ROW_ICON_SIZE = 16;

static QFont title_font()
{
    auto font = QApplication::font();
    font.setPixelSize(13);
    return font;
}

static QFont detail_font()
{
    auto font = QApplication::font();
    font.setPixelSize(12);
    return font;
}

static QFont key_font(int pixel_size)
{
    auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(pixel_size);
    return font;
}

// Matching

struct FuzzyMatch {
    int score { 0 };
    Vector<int> positions;
};

static bool is_word_start(QString const& text, int index)
{
    if (index == 0)
        return true;
    auto previous = text[index - 1];
    return !previous.isLetterOrNumber() || (previous.isLower() && text[index].isUpper());
}

// The pattern's characters in order in the text, best where they run together and start words. Text that holds the
// whole pattern comes first, the earlier the better.
static Optional<FuzzyMatch> fuzzy_match(QString const& pattern, QString const& text)
{
    if (pattern.isEmpty())
        return FuzzyMatch {};

    if (auto index = text.indexOf(pattern, 0, Qt::CaseInsensitive); index >= 0) {
        FuzzyMatch match;
        match.score = 1000 - index * 4 - static_cast<int>(text.size() - pattern.size());
        if (index == 0)
            match.score += 500;
        else if (is_word_start(text, index))
            match.score += 200;
        for (int i = 0; i < pattern.size(); ++i)
            match.positions.append(index + i);
        return match;
    }

    FuzzyMatch match;
    int text_index = 0;
    int previous = -2;
    for (auto character : pattern) {
        auto lower = character.toLower();
        while (text_index < text.size() && text[text_index].toLower() != lower)
            ++text_index;
        if (text_index >= text.size())
            return {};
        match.score += text_index == previous + 1 ? 15 : 0;
        match.score += is_word_start(text, text_index) ? 10 : 0;
        match.score -= text_index - previous - 1;
        match.positions.append(text_index);
        previous = text_index;
        ++text_index;
    }
    return match;
}

// Every place the text holds the pattern, for text that is matched as a whole, such as an address.
static Vector<int> substring_positions(QString const& pattern, QString const& text)
{
    Vector<int> positions;
    if (pattern.isEmpty())
        return positions;
    for (int index = text.indexOf(pattern, 0, Qt::CaseInsensitive); index >= 0; index = text.indexOf(pattern, index + pattern.size(), Qt::CaseInsensitive)) {
        for (int i = 0; i < pattern.size(); ++i)
            positions.append(index + i);
    }
    return positions;
}

// The panel

// The list above the status bar, attached to it as a part of it: it stands on the bar at the window's leading edge, in
// the bar's colors, with only its far top corner rounded. It holds a header that says what is listed, the rows, and a
// footer with the keys that work in it. It takes no focus, so the command line keeps the keys while it is clicked.
class CompletionPanel final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit CompletionPanel(QWidget* parent)
        : QWidget(parent)
    {
        setObjectName("LadybirdStatusBarPanel");
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
#if defined(AK_OS_MACOS)
        setAttribute(Qt::WA_DontCreateNativeAncestors);
        setAttribute(Qt::WA_NativeWindow);
#endif
        hide();
    }

    Function<void(size_t)> on_row_clicked;

    void set_rows(Vector<StatusBarRow> rows, QString header, QString footer, bool selectable, bool titles_are_keys)
    {
        m_rows = AK::move(rows);
        m_header = AK::move(header);
        m_footer = AK::move(footer);
        m_selectable = selectable;
        m_titles_are_keys = titles_are_keys;
        m_has_icons = any_of(m_rows, [](auto const& row) { return !row.icon.isNull(); });
        m_selected = {};
        m_hovered = {};
        m_first_visible = 0;
        update();
    }

    void set_selected_row(Optional<size_t> row)
    {
        m_selected = row;
        if (m_selected.has_value()) {
            if (*m_selected < m_first_visible)
                m_first_visible = *m_selected;
            else if (*m_selected >= m_first_visible + visible_row_count())
                m_first_visible = *m_selected + 1 - visible_row_count();
        }
        update();
    }

    void set_spans_bar(bool spans_bar)
    {
        m_spans_bar = spans_bar;
        update();
    }

    int preferred_height() const
    {
        return 2 * PANEL_PADDING + (m_header.isEmpty() ? 0 : PANEL_HEADER_HEIGHT) + static_cast<int>(visible_row_count()) * PANEL_ROW_HEIGHT
            + (m_footer.isEmpty() ? 0 : PANEL_FOOTER_HEIGHT);
    }

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        auto const& panel = Theme::panel();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        // NB: The panel meets the bar along its bottom edge, so only its top edge and its far edge are drawn, and only
        //     the corner between them is rounded. Where it spans the whole bar, it has no far edge.
        auto const& chrome = Theme::chrome(*this);
        auto spans_bar = m_spans_bar;
        QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, spans_bar ? 0.5 : -0.5, 0.5);
        QPainterPath card;
        card.moveTo(bounds.bottomLeft());
        card.lineTo(bounds.topLeft());
        if (spans_bar) {
            card.lineTo(bounds.topRight());
        } else {
            card.lineTo(bounds.right() - PANEL_RADIUS, bounds.top());
            card.quadTo(bounds.topRight(), QPointF(bounds.right(), bounds.top() + PANEL_RADIUS));
        }
        card.lineTo(bounds.bottomRight());
        painter.fillPath(card, chrome.toolbar);
        QPainterPath edge;
        edge.moveTo(bounds.topLeft());
        if (spans_bar) {
            edge.lineTo(bounds.topRight());
        } else {
            edge.lineTo(bounds.right() - PANEL_RADIUS, bounds.top());
            edge.quadTo(bounds.topRight(), QPointF(bounds.right(), bounds.top() + PANEL_RADIUS));
            edge.lineTo(bounds.bottomRight());
        }
        painter.setPen(QPen(chrome.divider, 1));
        painter.drawPath(edge);

        int y = PANEL_PADDING;
        auto content_left = PANEL_PADDING;
        auto content_width = width() - 2 * PANEL_PADDING;

        if (!m_header.isEmpty()) {
            auto font = detail_font();
            font.setPixelSize(11);
            font.setWeight(QFont::DemiBold);
            // NB: A header that names keys keeps their case, as g and G are different keys.
            if (!m_titles_are_keys) {
                font.setCapitalization(QFont::AllUppercase);
                font.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
            }
            painter.setFont(font);
            painter.setPen(panel.muted);
            auto header_rect = QRect(content_left + 10, y, content_width - 20, PANEL_HEADER_HEIGHT);
            painter.drawText(header_rect, Qt::AlignVCenter | Qt::AlignLeft, m_header);
            if (m_rows.size() > visible_row_count()) {
                auto range = QStringLiteral("%1–%2 of %3").arg(m_first_visible + 1).arg(m_first_visible + visible_row_count()).arg(m_rows.size());
                painter.drawText(header_rect, Qt::AlignVCenter | Qt::AlignRight, range);
            }
            y += PANEL_HEADER_HEIGHT;
        }

        auto column_width = title_column_width(content_width);
        for (size_t i = 0; i < visible_row_count(); ++i) {
            auto index = m_first_visible + i;
            paint_row(painter, m_rows[index], QRect(content_left, y, content_width, PANEL_ROW_HEIGHT), column_width,
                m_selectable && m_selected == index, m_selectable && m_hovered == index);
            y += PANEL_ROW_HEIGHT;
        }

        if (!m_footer.isEmpty()) {
            painter.setPen(panel.separator_soft);
            painter.drawLine(content_left + 10, y + 2, content_left + content_width - 10, y + 2);
            auto font = detail_font();
            font.setPixelSize(11);
            painter.setFont(font);
            painter.setPen(panel.muted);
            painter.drawText(QRect(content_left + 10, y + 3, content_width - 20, PANEL_FOOTER_HEIGHT - 3), Qt::AlignVCenter | Qt::AlignLeft, m_footer);
        }
    }

    virtual void mouseMoveEvent(QMouseEvent* event) override
    {
        auto row = row_at(event->position().toPoint());
        if (row != m_hovered) {
            m_hovered = row;
            update();
        }
    }

    virtual void leaveEvent(QEvent*) override
    {
        m_hovered = {};
        update();
    }

    virtual void mousePressEvent(QMouseEvent* event) override
    {
        event->accept();
        if (!m_selectable || event->button() != Qt::LeftButton)
            return;
        if (auto row = row_at(event->position().toPoint()); row.has_value() && on_row_clicked)
            on_row_clicked(*row);
    }

    virtual void wheelEvent(QWheelEvent* event) override
    {
        event->accept();
        if (m_rows.size() <= visible_row_count())
            return;
        auto steps = event->angleDelta().y() / 120;
        auto first = static_cast<int>(m_first_visible) - steps;
        m_first_visible = static_cast<size_t>(clamp(first, 0, static_cast<int>(m_rows.size() - visible_row_count())));
        update();
    }

private:
    size_t visible_row_count() const { return min(m_rows.size(), static_cast<size_t>(PANEL_MAX_VISIBLE_ROWS)); }

    Optional<size_t> row_at(QPoint position) const
    {
        auto top = PANEL_PADDING + (m_header.isEmpty() ? 0 : PANEL_HEADER_HEIGHT);
        if (position.y() < top || position.x() < PANEL_PADDING || position.x() >= width() - PANEL_PADDING)
            return {};
        auto row = static_cast<size_t>((position.y() - top) / PANEL_ROW_HEIGHT);
        if (row >= visible_row_count())
            return {};
        return m_first_visible + row;
    }

    // The titles line up in a column as wide as the widest of them, so the details line up after them.
    int title_column_width(int content_width) const
    {
        auto font = m_titles_are_keys ? key_font(13) : title_font();
        font.setWeight(QFont::DemiBold);
        QFontMetrics metrics { font };
        int widest = 0;
        for (auto const& row : m_rows)
            widest = max(widest, metrics.horizontalAdvance(row.title));
        return clamp(widest + 4, 48, max(48, content_width * 2 / 5));
    }

    void paint_row(QPainter& painter, StatusBarRow const& row, QRect rect, int column_width, bool selected, bool hovered) const
    {
        auto const& panel = Theme::panel();
        if (selected || hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(selected ? Theme::selected_row() : panel.control);
            painter.drawRoundedRect(QRectF(rect), ROW_CORNER_RADIUS, ROW_CORNER_RADIUS);
        }

        auto text_color = selected ? QColor(Qt::white) : panel.text;
        auto detail_color = selected ? QColor(255, 255, 255, 210) : panel.muted;
        auto match_color = selected ? QColor(Qt::white) : Theme::accent();

        int x = rect.left() + 10;
        auto right = rect.right() - 10;

        // NB: When any row has an icon, every row keeps room for one, so the titles line up.
        if (m_has_icons) {
            QRect icon_rect(x, rect.top() + (rect.height() - ROW_ICON_SIZE) / 2, ROW_ICON_SIZE, ROW_ICON_SIZE);
            if (!row.icon.isNull())
                row.icon.paint(&painter, icon_rect);
            else
                create_chrome_icon(ChromeIcon::Globe, selected ? QColor(Qt::white) : panel.muted).paint(&painter, icon_rect);
            x = icon_rect.right() + 1 + 10;
        }

        // The keys bound to the row sit at its end, as small key caps.
        auto cap_font = key_font(11);
        QFontMetrics cap_metrics { cap_font };
        for (auto i = row.keys.size(); i > 0; --i) {
            auto const& key = row.keys[i - 1];
            auto cap_width = cap_metrics.horizontalAdvance(key) + 12;
            QRect cap_rect(right - cap_width + 1, rect.top() + (rect.height() - 16) / 2, cap_width, 16);
            if (cap_rect.left() < x + column_width + 40)
                break;
            painter.setPen(Qt::NoPen);
            painter.setBrush(selected ? QColor(255, 255, 255, 46) : panel.control);
            painter.drawRoundedRect(QRectF(cap_rect), 4, 4);
            painter.setPen(selected ? QColor(Qt::white) : panel.body);
            painter.setFont(cap_font);
            painter.drawText(cap_rect, Qt::AlignCenter, key);
            right = cap_rect.left() - 6;
        }

        auto title_rect = QRect(x, rect.top(), min(column_width, right - x), rect.height());
        draw_text(painter, title_rect, row.title, row.title_matches, m_titles_are_keys ? key_font(13) : title_font(), text_color, match_color);

        auto detail_left = title_rect.right() + 1 + 16;
        if (!row.detail.isEmpty() && right - detail_left > 24)
            draw_text(painter, QRect(detail_left, rect.top(), right - detail_left, rect.height()), row.detail, row.detail_matches, detail_font(), detail_color, match_color);
    }

    // The text, elided to fit, with the characters that match drawn heavier and in the accent color.
    static void draw_text(QPainter& painter, QRect const& rect, QString const& text, Vector<int> const& matches, QFont const& font, QColor color, QColor match_color)
    {
        if (rect.width() <= 0)
            return;
        auto elided = QFontMetrics(font).elidedText(text, Qt::ElideRight, rect.width());
        // NB: Elision ends the text in an ellipsis, so no match past where it starts is shown.
        auto shown_length = elided == text ? text.size() : elided.size() - 1;

        QList<QTextLayout::FormatRange> formats;
        for (auto position : matches) {
            if (position >= shown_length)
                continue;
            QTextCharFormat format;
            format.setFontWeight(QFont::DemiBold);
            format.setForeground(match_color);
            formats.append({ position, 1, format });
        }

        QTextLayout layout(elided, font);
        layout.setFormats(formats);
        layout.beginLayout();
        auto line = layout.createLine();
        line.setLineWidth(rect.width());
        layout.endLayout();
        painter.setPen(color);
        layout.draw(&painter, QPointF(rect.left(), rect.top() + (rect.height() - QFontMetrics(font).height()) / 2.0), {}, rect);
    }

    Vector<StatusBarRow> m_rows;
    QString m_header;
    QString m_footer;
    bool m_selectable { true };
    bool m_titles_are_keys { false };
    bool m_has_icons { false };
    bool m_spans_bar { false };
    Optional<size_t> m_selected;
    Optional<size_t> m_hovered;
    size_t m_first_visible { 0 };
};

// The tabs, in the vim layout

static constexpr int TAB_MAX_TITLE_WIDTH = 150;
static constexpr int TAB_PADDING = 8;
static constexpr int TAB_GAP = 2;
static constexpr int TAB_OVERFLOW_WIDTH = 30;
static constexpr int TAB_STATE_ICON_SIZE = 12;
static constexpr int TAB_STATE_ICON_GAP = 3;
static constexpr int TAB_LOADING_INDICATOR_WIDTH = 14;
static constexpr int TAB_ATTENTION_INDICATOR_WIDTH = 8;
static constexpr qreal TAB_ATTENTION_DOT_RADIUS = 2.5;

// The accent, a little of it over the bar, so the current tab stands out without taking over the bar.
static QColor current_tab_fill(Theme::ChromeColors const& chrome)
{
    auto accent = Theme::accent();
    auto const& bar = chrome.toolbar;
    auto mix = [](int bar_channel, int accent_channel) { return (bar_channel * 7 + accent_channel * 3) / 10; };
    return QColor(mix(bar.red(), accent.red()), mix(bar.green(), accent.green()), mix(bar.blue(), accent.blue()));
}

static QIcon pin_icon(QColor color)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(8, 8);
    painter.rotate(45);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(-2.5, -5.5, 5, 5.5), 1.5, 1.5);
    painter.setPen(QPen(color, 1.25, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(0, 0), QPointF(0, 5.5));
    return QIcon(pixmap);
}

// The window's tabs as tmux lists its windows: a number and a title each, with the current one raised. Where they don't
// all fit, those nearest the current one show, and the count of the others stands at either end. A click selects a tab
// and a middle click closes it. The wheel, or a click on a count, scrolls the list to the tabs out of sight, and the list
// comes back to the current tab once another is selected.
// NB: The wheel never switches tabs, as the bar lies right under the page, where a scroll of the page that goes a little
//     too far would land.
class StatusBarTabs final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    StatusBarTabs(TabWidget& tab_widget, QWidget* parent)
        : QWidget(parent)
        , m_tab_widget(tab_widget)
    {
        // NB: The list is no place to move the window from, as the window would take its clicks for a drag.
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        m_loading_animation = new QTimer(this);
        m_loading_animation->setInterval(16);
        connect(m_loading_animation, &QTimer::timeout, this, [this] { update(); });
        update_style();
    }

    void refresh()
    {
        // NB: Once another tab is selected, the list follows it again, however it was scrolled.
        if (auto current = m_tab_widget.current_index(); current != m_followed_tab) {
            m_followed_tab = current;
            m_first_tab = {};
        }
        updateGeometry();
        update_loading_animation();
        update();
    }

    void update_style()
    {
        auto const& chrome = Theme::chrome(*this);
        m_audio_icon = create_chrome_icon(ChromeIcon::Volume, chrome.muted);
        m_muted_audio_icon = create_chrome_icon(ChromeIcon::VolumeMuted, chrome.muted);
        m_location_icon = create_chrome_icon(ChromeIcon::Location, Theme::accent());
        m_microphone_icon = create_chrome_icon(ChromeIcon::Microphone, Theme::accent());
        m_camera_icon = create_chrome_icon(ChromeIcon::Camera, Theme::accent());
        m_pinned_icon = pin_icon(chrome.muted);
        update();
    }

    virtual QSize sizeHint() const override
    {
        int width = 0;
        for (int i = 0; i < m_tab_widget.count(); ++i)
            width += natural_width(i) + TAB_GAP;
        return { width, BAR_HEIGHT };
    }

    virtual QSize minimumSizeHint() const override
    {
        auto current = m_tab_widget.current_index();
        return { current >= 0 ? min(natural_width(current), 120) : 0, BAR_HEIGHT };
    }

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        auto const& chrome = Theme::chrome(*this);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        auto layout = lay_out();
        auto number_font = key_font(12);
        number_font.setWeight(QFont::Bold);
        auto tab_font = font();
        // NB: The number and the title share a baseline, which centers the title's capitals in the bar. Centering each
        //     in its own font's line box would leave them at different heights.
        QFontMetricsF tab_metrics { tab_font };
        auto cap_height = tab_metrics.capHeight() > 0 ? tab_metrics.capHeight() : tab_metrics.ascent() * 0.7;
        auto baseline = qRound((height() + cap_height) / 2);

        for (auto const& segment : layout.segments) {
            auto* tab = m_tab_widget.tab(segment.index);
            if (!tab)
                continue;
            auto states = state_of(segment.index);
            auto is_current = segment.index == m_tab_widget.current_index();
            // NB: The current tab is a block of the bar's whole height, as vim's tab line shows it.
            auto rect = segment.rect;
            painter.save();
            painter.setClipRect(rect);
            if (is_current)
                painter.fillRect(rect, current_tab_fill(chrome));

            int x = rect.left() + TAB_PADDING;
            auto number = QString::number(segment.index + 1);
            painter.setFont(number_font);
            painter.setPen(is_current ? chrome.text : chrome.muted);
            auto number_width = QFontMetrics(number_font).horizontalAdvance(number);
            painter.drawText(QPoint(x, baseline), number);
            x += number_width + 5;

            // NB: A loading tab spins in the place a favicon's loading ring takes on the tab strip, so it reads as the
            //     same state, not as a dot that is easy to miss.
            if (states.loading || states.unloaded) {
                auto center = QPointF(x + TAB_LOADING_INDICATOR_WIDTH / 2.0, QRectF(rect).center().y());
                if (states.loading) {
                    // NB: The current tab is tinted with the accent, so its ring uses text ink to stay visible.
                    Optional<QColor> ring_color;
                    Optional<QColor> ring_track_color;
                    if (is_current) {
                        ring_color = chrome.text;
                        auto track = chrome.text;
                        track.setAlphaF(Theme::is_dark(*this) ? 0.32 : 0.25);
                        ring_track_color = track;
                    }
                    ChromeStyle::paint_loading_ring(painter, Theme::chrome_palette(*this), center, ChromeStyle::LoadingRingSize::Compact,
                        states.waiting_for_response ? ChromeStyle::LoadingPhase::WaitingForResponse : ChromeStyle::LoadingPhase::Receiving,
                        ring_color, ring_track_color);
                } else {
                    painter.save();
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(chrome.muted, 1.5));
                    painter.drawEllipse(center, 4.0, 4.0);
                    painter.restore();
                }
                x += TAB_LOADING_INDICATOR_WIDTH;
            }

            if (states.needs_attention) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::accent());
                painter.drawEllipse(QPointF(x + TAB_ATTENTION_INDICATOR_WIDTH / 2.0, QRectF(rect).center().y()), TAB_ATTENTION_DOT_RADIUS, TAB_ATTENTION_DOT_RADIUS);
                x += TAB_ATTENTION_INDICATOR_WIDTH;
            }

            auto icons_width = state_icons_width(states);
            auto title_right = rect.right() - TAB_PADDING;
            if (icons_width > 0) {
                auto icon_x = rect.right() - TAB_PADDING - icons_width + 1;
                auto icon_y = rect.top() + (rect.height() - TAB_STATE_ICON_SIZE) / 2;
                auto draw_icon = [&](QIcon const& icon) {
                    icon.paint(&painter, QRect(icon_x, icon_y, TAB_STATE_ICON_SIZE, TAB_STATE_ICON_SIZE));
                    icon_x += TAB_STATE_ICON_SIZE + TAB_STATE_ICON_GAP;
                };
                if (states.pinned)
                    draw_icon(m_pinned_icon);
                if (states.shows_audio)
                    draw_icon(states.audio_muted ? m_muted_audio_icon : m_audio_icon);
                if (states.using_location)
                    draw_icon(m_location_icon);
                if (states.using_microphone)
                    draw_icon(m_microphone_icon);
                if (states.using_camera)
                    draw_icon(m_camera_icon);
                title_right -= icons_width + TAB_STATE_ICON_GAP;
            }

            painter.setFont(tab_font);
            painter.setPen(is_current ? chrome.text : chrome.muted);
            auto title_width = title_right - x + 1;
            if (title_width > 0)
                painter.drawText(QPoint(x, baseline), QFontMetrics(tab_font).elidedText(title_of(segment.index), Qt::ElideRight, title_width));

            // NB: A tab in a container carries the same stripe of the container's colour as it does on the tab strip.
            if (auto container_id = tab->container_id(); container_id.has_value()) {
                auto stripe_width = rect.width() - 2 * TAB_PADDING;
                if (stripe_width > 0) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(Containers::color_of(*container_id));
                    painter.drawRoundedRect(QRectF(rect.left() + TAB_PADDING, rect.bottom() - 2.5, stripe_width, 2.5), 1.25, 1.25);
                }
            }
            painter.restore();
        }

        painter.setFont(key_font(11));
        painter.setPen(chrome.muted);
        if (layout.hidden_before > 0)
            painter.drawText(QRect(0, 0, TAB_OVERFLOW_WIDTH, height()), Qt::AlignCenter, QStringLiteral("‹%1").arg(layout.hidden_before));
        if (layout.hidden_after > 0)
            painter.drawText(QRect(layout.end, 0, TAB_OVERFLOW_WIDTH, height()), Qt::AlignCenter, QStringLiteral("%1›").arg(layout.hidden_after));
    }

    virtual void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        update_loading_animation();
    }

    virtual void hideEvent(QHideEvent* event) override
    {
        QWidget::hideEvent(event);
        update_loading_animation();
    }

    virtual void contextMenuEvent(QContextMenuEvent* event) override
    {
        auto* window = as_if<BrowserWindow>(this->window());
        if (auto index = segment_at(event->pos()); index.has_value()) {
            if (auto* tab = m_tab_widget.tab(*index); tab && tab->context_menu()) {
                event->accept();
                execute_context_menu(*tab->context_menu(), event->globalPos());
                return;
            }
        }
        if (window) {
            event->accept();
            window->show_window_context_menu(event->globalPos());
            return;
        }
        QWidget::contextMenuEvent(event);
    }

    virtual void mousePressEvent(QMouseEvent* event) override
    {
        auto* window = as_if<BrowserWindow>(this->window());
        auto position = event->position().toPoint();

        // A click on a count of the tabs out of sight scrolls them into sight, a list's width at a time.
        auto layout = lay_out();
        if (event->button() == Qt::LeftButton && !layout.segments.is_empty()) {
            auto shown = static_cast<int>(layout.segments.size());
            if (layout.hidden_before > 0 && position.x() < TAB_OVERFLOW_WIDTH) {
                event->accept();
                return scroll_to(layout.segments.first().index - shown);
            }
            if (layout.hidden_after > 0 && position.x() >= layout.end && position.x() < layout.end + TAB_OVERFLOW_WIDTH) {
                event->accept();
                return scroll_to(layout.segments.last().index + 1);
            }
        }

        auto index = segment_at(position);
        if (!window || !index.has_value()) {
            event->ignore();
            return;
        }
        if (event->button() == Qt::LeftButton) {
            event->accept();
            window->activate_tab(*index);
        } else if (event->button() == Qt::MiddleButton) {
            event->accept();
            window->request_to_close_tab(*index);
        } else {
            event->ignore();
        }
    }

    virtual void wheelEvent(QWheelEvent* event) override
    {
        event->accept();
        auto layout = lay_out();
        if (layout.segments.is_empty() || (layout.hidden_before == 0 && layout.hidden_after == 0))
            return;

        // NB: A wheel turned either way, or a touchpad swiped sideways, scrolls the list a tab at a time. Up and left go
        //     back toward the first tab.
        m_wheel_delta += event->angleDelta().x() != 0 ? event->angleDelta().x() : event->angleDelta().y();
        auto steps = m_wheel_delta / 120;
        if (steps == 0)
            return;
        m_wheel_delta -= steps * 120;
        scroll_to(layout.segments.first().index - steps);
    }

private:
    struct TabState {
        bool loading { false };
        bool waiting_for_response { false };
        bool unloaded { false };
        bool pinned { false };
        bool needs_attention { false };
        bool shows_audio { false };
        bool audio_muted { false };
        bool using_location { false };
        bool using_microphone { false };
        bool using_camera { false };
    };

    TabState state_of(int index) const
    {
        TabState state;
        auto* tab = m_tab_widget.tab(index);
        if (!tab)
            return state;

        state.loading = tab->is_loading();
        state.waiting_for_response = tab->is_waiting_for_response();
        state.unloaded = !tab->is_loaded();
        state.pinned = tab->is_pinned();
        state.needs_attention = tab->needs_attention() && index != m_tab_widget.current_index();
        if (!tab->is_loaded())
            return state;

        auto const& view = tab->view();
        state.audio_muted = view.page_mute_state() == Web::HTML::MuteState::Muted;
        state.shows_audio = state.audio_muted || view.tab_indicator_visible(WebView::TabIndicator::PlayingAudio);
        state.using_location = view.tab_indicator_visible(WebView::TabIndicator::UsingLocation);
        state.using_microphone = view.tab_indicator_visible(WebView::TabIndicator::UsingMicrophone);
        state.using_camera = view.tab_indicator_visible(WebView::TabIndicator::UsingCamera);
        return state;
    }

    static int state_icons_width(TabState const& state)
    {
        int count = 0;
        if (state.pinned)
            ++count;
        if (state.shows_audio)
            ++count;
        if (state.using_location)
            ++count;
        if (state.using_microphone)
            ++count;
        if (state.using_camera)
            ++count;
        if (count == 0)
            return 0;
        return count * TAB_STATE_ICON_SIZE + (count - 1) * TAB_STATE_ICON_GAP;
    }

    // The spinner only needs repainting while a tab loads and the list can be seen.
    void update_loading_animation()
    {
        bool any_tab_loading = false;
        for (int i = 0; i < m_tab_widget.count() && !any_tab_loading; ++i) {
            if (auto* tab = m_tab_widget.tab(i))
                any_tab_loading = tab->is_loading();
        }

        auto should_run = any_tab_loading && isVisible();
        if (should_run && !m_loading_animation->isActive())
            m_loading_animation->start();
        else if (!should_run && m_loading_animation->isActive())
            m_loading_animation->stop();
    }

    void scroll_to(int first_tab)
    {
        m_first_tab = clamp(first_tab, 0, max(0, m_tab_widget.count() - 1));
        update();
    }

    struct Segment {
        int index { 0 };
        QRect rect;
    };
    struct Layout {
        Vector<Segment> segments;
        int hidden_before { 0 };
        int hidden_after { 0 };
        int end { 0 };
    };

    QString title_of(int index) const
    {
        auto* tab = m_tab_widget.tab(index);
        if (!tab)
            return {};
        auto title = tab->title();
        return title.isEmpty() ? QStringLiteral("New Tab") : title;
    }

    int natural_width(int index) const
    {
        auto states = state_of(index);
        auto number_font = key_font(12);
        number_font.setWeight(QFont::Bold);
        auto width = 2 * TAB_PADDING + QFontMetrics(number_font).horizontalAdvance(QString::number(index + 1)) + 5;
        if (states.loading || states.unloaded)
            width += TAB_LOADING_INDICATOR_WIDTH;
        if (states.needs_attention)
            width += TAB_ATTENTION_INDICATOR_WIDTH;
        auto icons_width = state_icons_width(states);
        if (icons_width > 0)
            width += TAB_STATE_ICON_GAP + icons_width;
        // NB: Text elides when it has exactly its own width, so it is given a little more.
        return width + min(QFontMetrics(font()).horizontalAdvance(title_of(index)) + 2, TAB_MAX_TITLE_WIDTH);
    }

    // The tabs that fit, grown out from the current one, alternately after and before it.
    Layout lay_out() const
    {
        Layout layout;
        auto count = m_tab_widget.count();
        auto current = m_tab_widget.current_index();
        if (count == 0 || current < 0)
            return layout;

        Vector<int> widths;
        int total = 0;
        for (int i = 0; i < count; ++i) {
            widths.append(natural_width(i));
            total += widths.last() + TAB_GAP;
        }

        int first = 0;
        int last = count - 1;
        if (total > width() && m_first_tab.has_value()) {
            // Scrolled by hand, the list starts at the tab scrolled to, and shows as many after it as fit. It doesn't
            // start so late that room is left over at its end.
            first = min(*m_first_tab, count - 1);
            while (first > 0) {
                int used = first - 1 > 0 ? TAB_OVERFLOW_WIDTH : 0;
                for (int i = first - 1; i < count; ++i)
                    used += widths[i] + TAB_GAP;
                if (used > width())
                    break;
                --first;
            }
            int used = first > 0 ? TAB_OVERFLOW_WIDTH : 0;
            last = first;
            used += widths[first] + TAB_GAP;
            while (last + 1 < count) {
                auto room_for_count = last + 2 < count ? TAB_OVERFLOW_WIDTH : 0;
                if (used + widths[last + 1] + TAB_GAP + room_for_count > width())
                    break;
                used += widths[++last] + TAB_GAP;
            }
        } else if (total > width()) {
            first = current;
            last = current;
            int used = widths[current] + TAB_GAP;
            auto room = width() - 2 * TAB_OVERFLOW_WIDTH;
            bool grew = true;
            while (grew) {
                grew = false;
                if (last + 1 < count && used + widths[last + 1] + TAB_GAP <= room) {
                    used += widths[++last] + TAB_GAP;
                    grew = true;
                }
                if (first > 0 && used + widths[first - 1] + TAB_GAP <= room) {
                    used += widths[--first] + TAB_GAP;
                    grew = true;
                }
            }
        }

        layout.hidden_before = first;
        layout.hidden_after = count - 1 - last;
        int x = layout.hidden_before > 0 ? TAB_OVERFLOW_WIDTH : 0;
        for (int i = first; i <= last; ++i) {
            // NB: The current tab keeps its whole width where it must squeeze, and the others give way.
            auto segment_width = min(widths[i], max(0, width() - x - (layout.hidden_after > 0 ? TAB_OVERFLOW_WIDTH : 0)));
            layout.segments.append({ i, QRect(x, 0, segment_width, height()) });
            x += segment_width + TAB_GAP;
        }
        layout.end = x;
        return layout;
    }

    Optional<int> segment_at(QPoint position) const
    {
        for (auto const& segment : lay_out().segments) {
            if (segment.rect.contains(position))
                return segment.index;
        }
        return {};
    }

    TabWidget& m_tab_widget;
    // Where the list was scrolled to by hand, if it was, rather than following the current tab.
    Optional<int> m_first_tab;
    int m_followed_tab { -1 };
    int m_wheel_delta { 0 };
    QTimer* m_loading_animation { nullptr };
    QIcon m_audio_icon;
    QIcon m_muted_audio_icon;
    QIcon m_location_icon;
    QIcon m_microphone_icon;
    QIcon m_camera_icon;
    QIcon m_pinned_icon;
};

// The bar

static QLabel* make_label(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    return label;
}

static QString command_line_placeholder()
{
    return QStringLiteral("open, tabopen, tab, help… or an address");
}

static constexpr int BUTTON_HEIGHT = 20;
static constexpr int BUTTON_ICON_SIZE = 14;
// The least room the address keeps in the vim layout, however many tabs there are.
static constexpr int MIN_ADDRESS_WIDTH = 180;

// A button on the bar, in the vim layout, that opens a popover above the bar or acts on the page. It is flat until hovered.
static QToolButton* make_button(QWidget* parent, Function<void()> on_click)
{
    auto* button = new QToolButton(parent);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setIconSize({ BUTTON_ICON_SIZE, BUTTON_ICON_SIZE });
    button->setFixedHeight(BUTTON_HEIGHT);
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    QObject::connect(button, &QToolButton::clicked, parent, [on_click = AK::move(on_click)] { on_click(); });
    return button;
}

static void set_button_ink(QToolButton& button, QColor ink, Theme::ChromeColors const& chrome)
{
    auto padding = button.text().isEmpty() ? 3 : 5;
    // NB: The bar updates as often as the hovered link changes, and a style sheet is costly to apply again.
    auto style_key = qformatted("{} {} {}", ink.name(QColor::HexArgb), padding, chrome.hover.name(QColor::HexArgb));
    if (button.property("ladybird_ink").toString() == style_key)
        return;
    button.setProperty("ladybird_ink", style_key);
    button.setStyleSheet(qformatted(
        "QToolButton {{ background: transparent; border: none; border-radius: 5px; color: {}; padding: 0 {}px; }}"
        "QToolButton:hover {{ background: {}; }}",
        ink.name(QColor::HexArgb), padding, chrome.hover.name(QColor::HexArgb)));
}

// The chip at the start of the bar: the vim mode of the page, or what the command line is for.
enum class Chip : u8 {
    Normal,
    Insert,
    PassNextKey,
    Hints,
    Command,
    Search,
};

static constexpr Chip s_chips[] = { Chip::Normal, Chip::Insert, Chip::PassNextKey, Chip::Hints, Chip::Command, Chip::Search };

static Chip chip_for_mode(WebView::VimKeysMode mode)
{
    switch (mode) {
    case WebView::VimKeysMode::Off:
    case WebView::VimKeysMode::Normal:
        return Chip::Normal;
    case WebView::VimKeysMode::Insert:
        return Chip::Insert;
    case WebView::VimKeysMode::PassNextKey:
        return Chip::PassNextKey;
    case WebView::VimKeysMode::Hints:
        return Chip::Hints;
    }
    VERIFY_NOT_REACHED();
}

static QString chip_text(Chip chip)
{
    switch (chip) {
    case Chip::Normal:
        return QStringLiteral("NORMAL");
    case Chip::Insert:
        return QStringLiteral("INSERT");
    case Chip::PassNextKey:
        return QStringLiteral("PASS");
    case Chip::Hints:
        return QStringLiteral("HINTS");
    case Chip::Command:
        return QStringLiteral("COMMAND");
    case Chip::Search:
        return QStringLiteral("SEARCH");
    }
    VERIFY_NOT_REACHED();
}

// Each chip has a color of its own, so the mode shows at a glance. The colors are gruvbox's, as its status line themes
// give them to vim's modes: the bright ones on a dark theme, and the faded ones on a light theme.
static QColor chip_color(Chip chip, bool is_dark)
{
    switch (chip) {
    case Chip::Normal:
        return is_dark ? QColor(0xa8, 0x99, 0x84) : QColor(0x7c, 0x6f, 0x64);
    case Chip::Insert:
        return is_dark ? QColor(0x83, 0xa5, 0x98) : QColor(0x07, 0x66, 0x78);
    case Chip::PassNextKey:
        return is_dark ? QColor(0xd3, 0x86, 0x9b) : QColor(0x8f, 0x3f, 0x71);
    case Chip::Hints:
        return is_dark ? QColor(0xfa, 0xbd, 0x2f) : QColor(0xb5, 0x76, 0x14);
    case Chip::Command:
        return is_dark ? QColor(0x8e, 0xc0, 0x7c) : QColor(0x42, 0x7b, 0x58);
    case Chip::Search:
        return is_dark ? QColor(0xfe, 0x80, 0x19) : QColor(0xaf, 0x3a, 0x03);
    }
    VERIFY_NOT_REACHED();
}

static void set_chip(QLabel& label, Chip chip)
{
    auto is_dark = Theme::is_dark(label);
    label.setText(chip_text(chip));
    auto palette = label.palette();
    palette.setColor(QPalette::Window, chip_color(chip, is_dark));
    // NB: gruvbox's darkest and lightest backgrounds, which read on its colors.
    palette.setColor(QPalette::WindowText, is_dark ? QColor(0x28, 0x28, 0x28) : QColor(0xfb, 0xf1, 0xc7));
    label.setPalette(palette);
}

static QIcon icon_from_png(Optional<ByteBuffer> const& png)
{
    if (!png.has_value() || png->is_empty())
        return {};
    QPixmap pixmap;
    if (!pixmap.loadFromData(png->data(), static_cast<uint>(png->size())))
        return {};
    return QIcon(pixmap);
}

StatusBar::StatusBar(TabWidget& tab_widget, QWidget* parent)
    : QWidget(parent)
    , WebView::SettingsObserver(Application::settings())
    , m_tab_widget(tab_widget)
{
    read_vim_keys_setting();
    setObjectName("LadybirdStatusBar");
    setFixedHeight(BAR_HEIGHT);
    // NB: Without a tab strip, as in the vim layout, the bar is where the window is moved from.
    setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 1, 0, 0);
    layout->setSpacing(0);

    m_status_row = new QWidget(this);
    m_status_row->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    auto* status_layout = new QHBoxLayout(m_status_row);
    status_layout->setContentsMargins(0, 0, BAR_HORIZONTAL_MARGIN, 0);
    status_layout->setSpacing(10);

    m_mode_label = make_label(m_status_row);
    m_mode_label->setAlignment(Qt::AlignCenter);
    m_mode_label->setContentsMargins(8, 0, 8, 0);
    m_mode_label->setAutoFillBackground(true);
    status_layout->addWidget(m_mode_label);

    m_tabs = new StatusBarTabs(m_tab_widget, m_status_row);
    m_tabs->hide();
    status_layout->addWidget(m_tabs);

    // The address, with the security button before it. In the vim layout it goes to the far end of the room the tabs
    // leave, and the button hugs it.
    m_address_row = new QWidget(m_status_row);
    m_address_row->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_address_row->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    auto* address_layout = new QHBoxLayout(m_address_row);
    address_layout->setContentsMargins(0, 0, 0, 0);
    address_layout->setSpacing(2);
    address_layout->addStretch(1);

    m_security_button = make_button(m_address_row, [this] {
        if (m_tab && m_tab->is_loaded())
            m_tab->show_site_settings_popover();
    });
    m_security_button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_security_button->hide();
    address_layout->addWidget(m_security_button);

    m_message_label = new ElidedLabel({}, Qt::ElideMiddle, m_address_row);
    m_message_label->setTextFormat(Qt::PlainText);
    m_message_label->set_prefers_text_width(true);
    m_message_label->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    address_layout->addWidget(m_message_label);
    address_layout->addStretch(0);
    m_address_layout = address_layout;

    status_layout->addWidget(m_address_row, 1);

    // What the page is up to, at the end of the bar.
    m_find_button = make_button(m_status_row, [this] {
        if (!m_tab || !m_tab->is_loaded())
            return;
        if (m_tab->find_match_count().value_or(0) > 0)
            m_tab->view().find_in_page_next_match();
        else
            open_search();
    });
    m_loading_label = make_label(m_status_row);
    m_loading_label->setText(QStringLiteral("Loading…"));
    m_zoom_button = make_button(m_status_row, [this] {
        if (m_tab && m_tab->is_loaded())
            m_tab->show_zoom_popover(m_tab->view().reset_zoom_action());
    });
    m_zoom_button->setToolTip(QStringLiteral("Zoom level"));
    m_tabs_label = make_label(m_status_row);
    m_downloads_button = make_button(m_status_row, [this] {
        if (auto* window = m_tab ? m_tab->browser_window() : nullptr)
            window->toolbar().show_downloads_popover();
    });
    m_downloads_button->hide();
    status_layout->addWidget(m_find_button);
    status_layout->addWidget(m_loading_label);
    status_layout->addWidget(m_zoom_button);
    status_layout->addWidget(m_tabs_label);
    status_layout->addWidget(m_downloads_button);

    // NB: The popovers that stand on the bar follow the part of it they stand on.
    m_reposition_popovers_timer = new QTimer(this);
    m_reposition_popovers_timer->setSingleShot(true);
    m_reposition_popovers_timer->setInterval(0);
    connect(m_reposition_popovers_timer, &QTimer::timeout, this, [this] {
        if (m_tab && is_vim_layout())
            m_tab->reposition_status_bar_popovers();
    });
    for (QWidget* widget : { static_cast<QWidget*>(m_security_button), static_cast<QWidget*>(m_message_label), static_cast<QWidget*>(m_zoom_button) })
        widget->installEventFilter(this);

    layout->addWidget(m_status_row, 1);

    m_command_row = new QWidget(this);
    auto* command_layout = new QHBoxLayout(m_command_row);
    command_layout->setContentsMargins(0, 0, BAR_HORIZONTAL_MARGIN, 0);
    command_layout->setSpacing(8);
    m_prompt_label = make_label(m_command_row);
    m_prompt_label->setAlignment(Qt::AlignCenter);
    m_prompt_label->setContentsMargins(8, 0, 8, 0);
    m_prompt_label->setAutoFillBackground(true);
    command_layout->addWidget(m_prompt_label);
    m_command_line = new QLineEdit(m_command_row);
    m_command_line->setObjectName("LadybirdStatusBarCommandLine");
    m_command_line->setFrame(false);
    m_command_line->setAccessibleName("Command line");
    m_command_line->setPlaceholderText(command_line_placeholder());
    m_command_line->installEventFilter(this);
    command_layout->addWidget(m_command_line, 1);
    m_command_row->hide();
    layout->addWidget(m_command_row, 1);

    connect(m_command_line, &QLineEdit::textEdited, this, [this] {
        m_typed_text = m_command_line->text();
        if (m_search_mode) {
            // The page highlights the matches as the search is typed.
            m_search_query = m_typed_text;
            if (m_tab && m_tab->is_loaded()) {
                if (m_search_query.isEmpty())
                    m_tab->view().find_in_page_end();
                else
                    m_tab->view().find_in_page(utf16_string_from_qstring(m_search_query));
            }
            update_status();
            return;
        }
        update_completions();
    });

    // NB: The panel lies over the page, so it is a child of the window's chrome rather than of the bar.
    m_panel = new CompletionPanel(&m_tab_widget);
    m_panel->on_row_clicked = [this](size_t row) {
        if (row >= m_rows.size())
            return;
        m_selected_row = row;
        m_command_line->setText(m_rows[row].text);
        run_command_line();
    };

    m_message_timer = new QTimer(this);
    m_message_timer->setSingleShot(true);
    m_message_timer->setInterval(3000);
    connect(m_message_timer, &QTimer::timeout, this, [this] {
        m_message = {};
        update_status();
    });

    m_key_hints_timer = new QTimer(this);
    m_key_hints_timer->setSingleShot(true);
    m_key_hints_timer->setInterval(300);
    connect(m_key_hints_timer, &QTimer::timeout, this, [this] { show_key_hints(); });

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
    if (!m_search_query.isEmpty()) {
        m_search_query = {};
        if (m_tab && m_tab->is_loaded())
            m_tab->view().find_in_page_end();
    }
    m_tabs_need_fit = true;

    for (auto const& connection : m_tab_connections)
        disconnect(connection);
    m_tab_connections.clear();

    m_tab = tab;
    if (m_tab && m_tab->is_loaded()) {
        auto update = [this] { update_status(); };
        auto* current_tab = m_tab.data();
        m_tab_connections.append(connect(current_tab, &Tab::hovered_link_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::vim_status_changed, this, [this] {
            update_status();
            update_key_hints();
        }));
        m_tab_connections.append(connect(current_tab, &Tab::loading_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::state_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::find_result_changed, this, update));
        m_tab_connections.append(connect(current_tab, &Tab::url_changed, this, [this] {
            // NB: A search is of the page it was made on.
            if (!m_search_query.isEmpty()) {
                m_search_query = {};
                if (m_tab && m_tab->is_loaded())
                    m_tab->view().find_in_page_end();
            }
            update_status();
        }));
        m_tab_connections.append(connect(&m_tab->view().reset_zoom_action(), &QAction::changed, this, update));
    }
    update_status();
    update_key_hints();
}

void StatusBar::update_visibility(bool chrome_visible)
{
    m_chrome_visible = chrome_visible;
    auto vim_layout = is_vim_layout();
    // NB: The vim layout is the page and the bar, so the bar stays in the window's chrome. When a page takes the screen
    //     for itself, the bar comes back only for the command line, so the page can still be navigated from it.
    auto show = (chrome_visible && (Application::settings().appearance().show_status_bar || vim_layout || m_command_line_open))
        || (vim_layout && m_command_line_open);
    // NB: The layout may have changed, which changes what the bar shows.
    update_status();
    if (show == !isHidden()) {
        if (m_tab && m_tab->is_loaded())
            m_tab->update_hover_label();
        return;
    }
    setVisible(show);
    if (!show)
        hide_rows();
    // NB: The page may have kept the hovered link to itself while the bar showed it.
    if (m_tab && m_tab->is_loaded())
        m_tab->update_hover_label();
}

void StatusBar::read_vim_keys_setting()
{
    m_vim_keys_enabled = vim_keys_enabled();
}

void StatusBar::browsing_behavior_changed()
{
    read_vim_keys_setting();
    update_status();
}

void StatusBar::tabs_changed()
{
    m_tabs_need_fit = true;
    // NB: The tab bar counts the tab once the change is done.
    QTimer::singleShot(0, this, [this] { update_status(); });
}

bool StatusBar::is_vim_layout() const
{
    return m_tab_widget.is_vim_layout();
}

bool StatusBar::shows_hovered_links() const
{
    return isVisible() && !is_vim_layout();
}

void StatusBar::show_message(QString const& message)
{
    m_message = message;
    m_message_timer->start();
    update_status();
}

// The end of the bar, for a popover with nothing on the bar to stand on. The downloads button, where there is one, is
// last on the bar, so the downloads popover stands on it.
QRect StatusBar::end_of_bar_rect() const
{
    if (m_downloads_button->isVisible())
        return QRect(m_downloads_button->mapTo(this, QPoint(0, 0)), m_downloads_button->size());
    return QRect(width() - BAR_HORIZONTAL_MARGIN - 1, 0, 1, height());
}

void StatusBar::set_downloads(bool has_downloads, Optional<double> active_progress, bool needs_attention, QString const& tooltip)
{
    m_has_downloads = has_downloads;
    m_active_download_progress = active_progress;
    m_downloads_need_attention = needs_attention;
    m_downloads_button->setToolTip(tooltip);
    m_downloads_button->setAccessibleName(tooltip);
    update_status();
}

QRect StatusBar::site_settings_anchor_rect() const
{
    // NB: While a link is hovered, the button gives way to it, and the popovers stand on the address's place instead.
    if (m_security_button->isVisible())
        return QRect(m_security_button->mapTo(this, QPoint(0, 0)), m_security_button->size());
    if (!m_message_label->text().isEmpty())
        return QRect(m_message_label->mapTo(this, QPoint(0, 0)), m_message_label->size());
    return end_of_bar_rect();
}

QRect StatusBar::zoom_anchor_rect() const
{
    if (m_zoom_button->isVisible())
        return QRect(m_zoom_button->mapTo(this, QPoint(0, 0)), m_zoom_button->size());
    return end_of_bar_rect();
}

enum class SecurityIndicator : u8 {
    VerifiedHTTPS,
    CertificateException,
    InsecureHTTP,
    LocalOrInternal,
};

static SecurityIndicator security_indicator_for(Tab& tab)
{
    auto const& url = tab.url();
    if (url.scheme() == "https"sv)
        return tab.view().has_trusted_certificate_exception() ? SecurityIndicator::CertificateException : SecurityIndicator::VerifiedHTTPS;
    if (url.scheme() == "http"sv && !(url.host().has_value() && url.host()->is_loopback_or_localhost()))
        return SecurityIndicator::InsecureHTTP;
    return SecurityIndicator::LocalOrInternal;
}

void StatusBar::update_status()
{
    auto const& chrome = Theme::chrome(*this);
    auto* tab = m_tab && m_tab->is_loaded() ? m_tab.data() : nullptr;
    auto* window = tab ? tab->browser_window() : nullptr;
    auto vim_layout = is_vim_layout();
    if (vim_layout != m_was_vim_layout) {
        // NB: The bar's search belongs to the bar, so it ends with the layout that shows it.
        if (!m_search_query.isEmpty()) {
            m_search_query = {};
            if (tab)
                tab->view().find_in_page_end();
        }
        m_was_vim_layout = vim_layout;
        m_tabs_need_fit = true;
    }

    // The mode
    auto mode = tab ? tab->vim_mode() : WebView::VimKeysMode::Normal;
    if (!m_vim_keys_enabled || mode == WebView::VimKeysMode::Off) {
        m_mode_label->hide();
    } else {
        set_chip(*m_mode_label, chip_for_mode(mode));
        m_mode_label->show();
    }

    // A note, the hovered link, or the page's address. In the vim layout, which has no address field, the address is
    // shortened as the field would show it, and the security button goes before it.
    auto message_palette = m_message_label->palette();
    bool shows_address = false;
    if (!m_message.isEmpty()) {
        m_message_label->setText(m_message);
        m_message_label->setToolTip(m_message);
        message_palette.setColor(QPalette::WindowText, chrome.text);
    } else if (tab && !vim_layout && !tab->hovered_link().isEmpty()) {
        // NB: In the vim layout the page shows the hovered link above the bar, where it doesn't cover the page.
        m_message_label->setText(tab->hovered_link());
        m_message_label->setToolTip(tab->hovered_link());
        message_palette.setColor(QPalette::WindowText, chrome.text);
    } else if (tab && !tab->url_is_hidden()) {
        auto address = qstring_from_ak_string(tab->url().serialize());
        auto shown_address = address;
        if (vim_layout && tab->url().scheme() == "https"sv)
            shown_address.remove(0, QStringLiteral("https://").length());
        m_message_label->setText(shown_address);
        m_message_label->setToolTip(address);
        message_palette.setColor(QPalette::WindowText, chrome.muted);
        shows_address = true;
    } else {
        m_message_label->setText({});
        m_message_label->setToolTip({});
    }
    m_message_label->setPalette(message_palette);
    // NB: The label is as wide as its text while there is room, so the security button stays beside it. The address
    //     stands at the far end of the bar in the vim layout, and at its start otherwise.
    m_message_label->setAlignment(Qt::AlignVCenter | (vim_layout ? Qt::AlignRight : Qt::AlignLeft));
    m_address_layout->setStretch(0, vim_layout ? 1 : 0);
    m_address_layout->setStretch(3, vim_layout ? 0 : 1);
    m_message_label->update();

    if (vim_layout && shows_address) {
        auto icon = ChromeIcon::SiteSettings;
        auto ink = chrome.muted;
        QString tooltip;
        switch (security_indicator_for(*tab)) {
        case SecurityIndicator::VerifiedHTTPS:
            icon = ChromeIcon::Lock;
            tooltip = QStringLiteral("Connection is secure");
            break;
        case SecurityIndicator::CertificateException:
            icon = ChromeIcon::Warning;
            ink = chrome.warning;
            tooltip = QStringLiteral("You chose to trust this site's certificate");
            break;
        case SecurityIndicator::InsecureHTTP:
            icon = ChromeIcon::Warning;
            ink = chrome.warning;
            tooltip = QStringLiteral("Connection is not secure");
            break;
        case SecurityIndicator::LocalOrInternal:
            tooltip = QStringLiteral("Site settings");
            break;
        }
        m_security_button->setIcon(create_chrome_icon(icon, ink));
        m_security_button->setToolTip(tooltip);
        m_security_button->show();
    } else {
        m_security_button->hide();
    }

    // The matches of a search made from the bar.
    if (tab && !m_search_query.isEmpty() && tab->find_match_count().has_value()) {
        auto total = *tab->find_match_count();
        auto ink = total == 0 ? chrome.warning : Theme::accent();
        m_find_button->setIcon(create_chrome_icon(ChromeIcon::Search, ink));
        m_find_button->setText(total == 0 ? QStringLiteral("No matches") : qformatted("{}/{}", tab->find_current_match() + 1, total));
        m_find_button->setToolTip(total == 0 ? qformatted("/{}: no matches", m_search_query) : qformatted("/{}: match {} of {}", m_search_query, tab->find_current_match() + 1, total));
        set_button_ink(*m_find_button, ink, chrome);
        m_find_button->show();
    } else {
        m_find_button->hide();
    }

    // NB: In the vim layout, the tabs mark those that load.
    m_loading_label->setVisible(!vim_layout && tab && tab->is_loading());

    auto* zoom_action = tab ? &tab->view().reset_zoom_action() : nullptr;
    m_zoom_button->setText(zoom_action ? zoom_action->text() : QString {});
    set_button_ink(*m_zoom_button, chrome.muted, chrome);
    m_zoom_button->setVisible(zoom_action && zoom_action->isVisible());

    // The downloads, in the vim layout only, as the toolbar has them otherwise. A download that goes on shows how far
    // it has come, and one that failed shows a warning.
    if (vim_layout && m_has_downloads) {
        auto ink = chrome.muted;
        if (m_downloads_need_attention)
            ink = chrome.warning;
        else if (m_active_download_progress.has_value())
            ink = Theme::accent();
        m_downloads_button->setIcon(create_chrome_icon(ChromeIcon::Download, ink));
        m_downloads_button->setText(m_active_download_progress.has_value() ? qformatted("{}%", static_cast<int>(*m_active_download_progress * 100)) : QString {});
        m_downloads_button->setToolButtonStyle(m_downloads_button->text().isEmpty() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        set_button_ink(*m_downloads_button, ink, chrome);
        m_downloads_button->show();
    } else {
        m_downloads_button->hide();
    }

    // NB: Outside the vim layout, the toolbar has the buttons for the site and the zoom, and the bar only tells.
    for (auto* button : { m_find_button, m_zoom_button })
        button->setAttribute(Qt::WA_TransparentForMouseEvents, !vim_layout);

    if (window && !vim_layout) {
        auto index = window->tab_index(tab);
        m_tabs_label->setText(QStringLiteral("[%1/%2]").arg(index + 1).arg(window->tab_count()));
        m_tabs_label->setVisible(index >= 0);
    } else {
        m_tabs_label->hide();
    }

    // In the vim layout, the bar lists the tabs between the mode and the address.
    m_tabs->setVisible(vim_layout);
    if (vim_layout) {
        auto room = room_for_tabs();
        if (m_tabs_need_fit || room != m_last_fit_room) {
            fit_tabs();
            m_tabs_need_fit = false;
        }
    } else {
        m_tabs_need_fit = true;
        m_last_fit_room = -1;
    }
}

// The tabs take the room the rest of the bar leaves them, short of the least room the address keeps.
int StatusBar::room_for_tabs() const
{
    auto* status_layout = m_status_row->layout();
    auto spacing = status_layout->spacing();
    auto margins = status_layout->contentsMargins();

    int room = m_status_row->width() - margins.left() - margins.right();
    for (auto* widget : { static_cast<QWidget*>(m_mode_label), static_cast<QWidget*>(m_find_button), static_cast<QWidget*>(m_zoom_button), static_cast<QWidget*>(m_downloads_button) }) {
        // NB: The mode chip has a fixed width, which its size hint doesn't know.
        if (!widget->isHidden())
            room -= widget->sizeHint().expandedTo(widget->minimumSize()).boundedTo(widget->maximumSize()).width() + spacing;
    }
    // The spacing between the tabs and the address, and the address's least room.
    room -= spacing;
    // NB: The address keeps its least room whatever its text is, so the tabs don't move as the address or a link under
    //     the pointer grows or shrinks.
    room -= MIN_ADDRESS_WIDTH;
    return room;
}

void StatusBar::fit_tabs()
{
    auto room = room_for_tabs();
    // NB: The current tab keeps its room, even where the address then has less than its least.
    auto tabs_width = max(m_tabs->minimumSizeHint().width(), min(room, m_tabs->sizeHint().width()));
    m_tabs->setFixedWidth(tabs_width);
    m_tabs->refresh();
    m_last_fit_room = room;
}

void StatusBar::update_style()
{
    auto const& chrome = Theme::chrome(*this);

    auto bar_font = QApplication::font();
    bar_font.setPixelSize(13);
    setFont(bar_font);

    auto chip_font = bar_font;
    chip_font.setPixelSize(12);
    chip_font.setWeight(QFont::Bold);
    chip_font.setLetterSpacing(QFont::AbsoluteSpacing, 0.5);
    m_mode_label->setFont(chip_font);
    m_prompt_label->setFont(chip_font);
    // NB: The chips keep one width, whatever they say, so nothing after them moves as the mode changes, or as the
    //     command line opens in the bar's place.
    int chip_width = 0;
    for (auto chip : s_chips)
        chip_width = max(chip_width, QFontMetrics(chip_font).horizontalAdvance(chip_text(chip)));
    chip_width += m_mode_label->contentsMargins().left() + m_mode_label->contentsMargins().right() + 2;
    m_mode_label->setFixedWidth(chip_width);
    m_prompt_label->setFixedWidth(chip_width);
    set_chip(*m_prompt_label, m_search_mode ? Chip::Search : Chip::Command);

    set_button_ink(*m_security_button, chrome.muted, chrome);
    for (auto* label : { m_loading_label, m_tabs_label }) {
        auto palette = label->palette();
        palette.setColor(QPalette::WindowText, chrome.muted);
        label->setPalette(palette);
    }

    // The command line is part of the bar, rather than a field of its own on it.
    auto selection = Theme::address_field_text_selection(palette(), QPalette::Active);
    m_command_line->setStyleSheet(qformatted("QLineEdit#LadybirdStatusBarCommandLine {{ background: transparent; border: none; color: {}; "
                                             "selection-background-color: {}; selection-color: {}; padding: 0; }}",
        chrome.text.name(), selection.background.name(QColor::HexArgb), selection.text.name()));
    auto line_palette = m_command_line->palette();
    line_palette.setColor(QPalette::PlaceholderText, chrome.muted);
    m_command_line->setPalette(line_palette);
    m_command_line->setFont(title_font());

    m_tabs->update_style();
    m_tabs_need_fit = true;
    update_status();
    update();
    m_panel->update();
}

// NB: In the vim layout, the bar is all there is of the chrome, so it offers the window's menu, which can change the
//     layout back.
void StatusBar::contextMenuEvent(QContextMenuEvent* event)
{
    if (auto* window = as_if<BrowserWindow>(this->window())) {
        window->show_window_context_menu(event->globalPos());
        event->accept();
    }
}

void StatusBar::paintEvent(QPaintEvent*)
{
    auto const& chrome = Theme::chrome(*this);
    QPainter painter(this);
    painter.fillRect(rect(), chrome.toolbar);
    // NB: Under the panel, the bar has no edge, so the two read as one.
    auto edge_start = m_panel && m_panel->isVisible() ? m_panel->width() : 0;
    painter.fillRect(QRect(edge_start, 0, width() - edge_start, 1), chrome.divider);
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
    if (is_vim_layout()) {
        m_tabs_need_fit = true;
        update_status();
    }
    position_panel();
    m_reposition_popovers_timer->start();
}

void StatusBar::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    position_panel();
    m_reposition_popovers_timer->start();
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

    // NB: The keys that led here are done with, so their hints go.
    if (m_panel_content == PanelContent::KeyHints)
        hide_rows();

    m_status_row->hide();
    m_command_row->show();
    m_command_line->setText(text);
    m_typed_text = text;

    // The argument, such as the address that "open" starts with, is selected, so typing replaces it.
    auto space = text.indexOf(' ');
    if (space >= 0 && space + 1 < text.size())
        m_command_line->setSelection(space + 1, text.size() - space - 1);
    else
        m_command_line->setCursorPosition(text.size());

    // NB: A line edit focused for a shortcut selects all of its text, which the next key would replace.
    m_command_line->setFocus(Qt::OtherFocusReason);
    update_completions();
}

bool StatusBar::clear_search()
{
    if (m_search_query.isEmpty())
        return false;
    m_search_query = {};
    if (m_tab && m_tab->is_loaded())
        m_tab->view().find_in_page_end();
    update_status();
    return true;
}

void StatusBar::open_search()
{
    if (!m_search_query.isEmpty() && m_tab && m_tab->is_loaded())
        m_tab->view().find_in_page_end();
    m_search_mode = true;
    m_search_query = {};
    set_chip(*m_prompt_label, Chip::Search);
    m_command_line->setPlaceholderText("Find in page   ·   Enter keeps it for n and N   ·   Esc clears it");
    open_command_line({});
    if (!m_command_line_open) {
        m_search_mode = false;
        set_chip(*m_prompt_label, Chip::Command);
        m_command_line->setPlaceholderText(command_line_placeholder());
    }
}

void StatusBar::close_command_line()
{
    if (!m_command_line_open)
        return;
    m_command_line_open = false;
    if (m_suggestion_provider)
        m_suggestion_provider->cancel();
    ++m_suggestion_query_id;

    // NB: The page takes the focus back before the command line hides. Hiding the focused command line first would have
    //     Qt hand the focus to the next widget in the window, such as the Ladybird button, where the vim keys don't
    //     reach the page.
    // NB: hasFocus() is false while the window is in the background, where the command line still holds the window's
    //     focus and would keep it, hidden.
    if (window()->focusWidget() == m_command_line && m_tab && m_tab->is_loaded())
        m_tab->view().setFocus();

    hide_rows();
    m_command_row->hide();
    m_status_row->show();
    m_command_line->clear();
    if (m_search_mode) {
        m_search_mode = false;
        set_chip(*m_prompt_label, Chip::Command);
        m_command_line->setPlaceholderText(command_line_placeholder());
    }
    update_visibility(m_chrome_visible);
    update_status();
}

bool StatusBar::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_security_button || watched == m_message_label || watched == m_zoom_button) {
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide:
            m_reposition_popovers_timer->start();
            break;
        default:
            break;
        }
        return false;
    }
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
    auto selectable = m_panel_content == PanelContent::Completions && !m_rows.is_empty();
    switch (key_event->key()) {
    case Qt::Key_Escape:
        if (m_search_mode) {
            m_search_query = {};
            if (m_tab && m_tab->is_loaded())
                m_tab->view().find_in_page_end();
        }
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
        if (selectable)
            select_completion(+1);
        return true;
    case Qt::Key_Up:
        if (selectable)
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

static QString completion_footer()
{
    return QStringLiteral("Tab next   ·   Shift+Tab previous   ·   Enter run   ·   Esc close");
}

static QStringList qstring_list(Vector<String> const& strings, size_t limit = 2)
{
    QStringList list;
    for (size_t i = 0; i < min(strings.size(), limit); ++i)
        list.append(qstring_from_ak_string(strings[i]));
    return list;
}

void StatusBar::update_completions()
{
    if (m_search_mode) {
        hide_rows();
        return;
    }
    m_selected_row = {};
    ++m_suggestion_query_id;
    if (m_suggestion_provider)
        m_suggestion_provider->cancel();

    auto text = m_typed_text;
    auto space = text.indexOf(' ');

    // Before a space, the commands are completed.
    if (space < 0) {
        auto typed = text.trimmed();
        struct Scored {
            StatusBarRow row;
            int score;
            size_t order;
        };
        Vector<Scored> scored;
        size_t order = 0;
        for (auto const& command : browser_commands()) {
            ++order;
            if (!command.is_listed)
                continue;
            auto name = qstring_from_ak_string(command.name);
            auto match = fuzzy_match(typed, name);
            QStringList aliases;
            for (auto alias : command.aliases) {
                auto alias_text = qstring_from_ak_string(alias);
                aliases.append(alias_text);
                // NB: A short name typed in full, such as "o", leads to its command.
                if (!typed.isEmpty() && alias_text.compare(typed, Qt::CaseInsensitive) == 0)
                    match = FuzzyMatch { 3000, {} };
            }
            if (!match.has_value())
                continue;

            StatusBarRow row;
            row.title = name;
            row.title_matches = match->positions;
            row.detail = qstring_from_ak_string(command.description);
            if (!aliases.isEmpty())
                row.detail = qformatted("{}   ·   {}", row.detail, aliases.join(QStringLiteral(", ")));
            row.keys = qstring_list(vim_keys_for_command(command));
            row.text = command.argument == BrowserCommand::Argument::None ? name : name + ' ';
            scored.append({ AK::move(row), match->score, order });
        }
        quick_sort(scored, [](auto const& a, auto const& b) {
            if (a.score != b.score)
                return a.score > b.score;
            return a.order < b.order;
        });
        Vector<StatusBarRow> rows;
        for (auto& entry : scored)
            rows.append(AK::move(entry.row));
        show_rows(PanelContent::Completions, AK::move(rows), QStringLiteral("Commands"), completion_footer());
        return;
    }

    auto command_text = text.left(space).trimmed();
    auto argument = text.mid(space + 1);
    auto command_name = ak_string_from_qstring(command_text);
    auto const* command = find_browser_command(command_name);
    if (!command) {
        hide_rows();
        return;
    }

    switch (command->argument) {
    case BrowserCommand::Argument::Location: {
        auto query = argument.trimmed();
        if (query.isEmpty()) {
            hide_rows();
            return;
        }
        // NB: Keep the current rows up while the next query runs, so typing doesn't hide and show the panel each key.
        m_panel->set_selected_row({});
        if (!m_suggestion_provider) {
            auto is_private = m_tab && m_tab->browser_window() ? m_tab->browser_window()->is_private() : WebView::IsPrivate::No;
            m_suggestion_provider = make<SuggestionProvider>(is_private);
        }
        auto query_id = m_suggestion_query_id;
        auto header = command->name == "tabopen"sv ? QStringLiteral("Open in a new tab") : QStringLiteral("Open");
        m_suggestion_provider->on_suggestions = [this, query_id, command_text, query, header](WebView::AutocompleteQueryID id, Vector<WebView::AutocompleteSuggestion> suggestions, WebView::AutocompleteResultKind) {
            if (id != query_id || query_id != m_suggestion_query_id || !m_command_line_open)
                return;
            auto const& panel = Theme::panel();
            Vector<StatusBarRow> rows;
            for (auto const& suggestion : suggestions) {
                // NB: Choosing a search engine needs the address field's own popover.
                if (suggestion.source == WebView::AutocompleteSuggestionSource::ChooseSearchEngine)
                    continue;
                auto suggestion_text = qstring_from_ak_string(suggestion.text);
                auto is_search = suggestion.source == WebView::AutocompleteSuggestionSource::Search;
                auto has_title = suggestion.title.has_value() && !suggestion.title->is_empty();

                StatusBarRow row;
                row.title = has_title ? qstring_from_ak_string(*suggestion.title) : suggestion_text;
                if (is_search)
                    row.detail = suggestion.subtitle.has_value() ? qstring_from_ak_string(*suggestion.subtitle) : QStringLiteral("Search");
                else if (suggestion.source == WebView::AutocompleteSuggestionSource::Bookmark)
                    row.detail = qformatted("Bookmark   ·   {}", suggestion_text);
                else if (has_title)
                    row.detail = suggestion_text;
                row.title_matches = substring_positions(query, row.title);
                row.detail_matches = substring_positions(query, row.detail);
                if (is_search)
                    row.icon = create_chrome_icon(ChromeIcon::Search, panel.muted);
                else if (auto icon = icon_from_png(suggestion.favicon_png); !icon.isNull())
                    row.icon = icon;
                else
                    row.icon = create_chrome_icon(ChromeIcon::Globe, panel.muted);
                row.text = command_text + ' ' + suggestion_text;
                row.destination_kind = is_search ? WebView::OmniboxDestinationKind::Search : WebView::OmniboxDestinationKind::URL;
                rows.append(AK::move(row));
            }
            show_rows(PanelContent::Completions, AK::move(rows), header, completion_footer());
        };
        m_suggestion_provider->query(query_id, ak_string_from_qstring(query), MAX_LOCATION_COMPLETIONS);
        return;
    }
    case BrowserCommand::Argument::Tab: {
        auto* window = m_tab ? m_tab->browser_window() : nullptr;
        if (!window) {
            hide_rows();
            return;
        }
        auto needle = argument.trimmed();
        Vector<StatusBarRow> rows;
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab)
                continue;
            auto number = QString::number(i + 1);
            auto title = tab->title();
            auto url = qstring_from_ak_string(tab->url().serialize());
            auto title_match = fuzzy_match(needle, title);
            auto url_positions = substring_positions(needle, url);
            if (!needle.isEmpty() && !number.startsWith(needle) && !title_match.has_value() && url_positions.is_empty())
                continue;

            StatusBarRow row;
            row.title = title.isEmpty() ? url : title;
            if (title_match.has_value() && !title.isEmpty())
                row.title_matches = title_match->positions;
            row.detail = url;
            row.detail_matches = url_positions;
            row.icon = tab->tab_icon();
            row.keys = { number };
            row.text = command_text + ' ' + number;
            rows.append(AK::move(row));
        }
        show_rows(PanelContent::Completions, AK::move(rows), QStringLiteral("Tabs"), completion_footer());
        return;
    }
    case BrowserCommand::Argument::Binding: {
        auto needle = argument.trimmed();
        struct Scored {
            StatusBarRow row;
            int score;
        };
        Vector<Scored> scored;
        for (auto const& mapping : current_vim_config().mappings) {
            auto keys = qstring_from_ak_string(mapping.key);
            auto description = qstring_from_ak_string(describe_vim_binding(mapping.value));
            auto key_match = needle.isEmpty() || keys.startsWith(needle);
            auto description_match = fuzzy_match(needle, description);
            if (!key_match && !description_match.has_value())
                continue;

            StatusBarRow row;
            row.title = keys;
            row.detail = description;
            if (!needle.isEmpty() && key_match) {
                for (int i = 0; i < needle.size(); ++i)
                    row.title_matches.append(i);
            } else if (description_match.has_value()) {
                row.detail_matches = description_match->positions;
            }
            // NB: Choosing a key that the browser runs runs its command. The engine's own, such as scrolling, are
            //     only listed.
            auto const* bound_command = find_browser_command(mapping.value.command);
            row.text = bound_command ? qstring_from_ak_string(bound_command->name) : m_typed_text;
            if (bound_command && !mapping.value.argument.is_empty())
                row.text = row.text + ' ' + qstring_from_ak_string(mapping.value.argument);
            auto score = key_match ? 10000 : description_match->score;
            scored.append({ AK::move(row), score });
        }
        quick_sort(scored, [](auto const& a, auto const& b) {
            if (a.score != b.score)
                return a.score > b.score;
            return a.row.title < b.row.title;
        });
        Vector<StatusBarRow> rows;
        for (auto& entry : scored)
            rows.append(AK::move(entry.row));
        show_rows(PanelContent::Completions, AK::move(rows), QStringLiteral("Vim keys"),
            QStringLiteral("Type keys or words to filter   ·   Enter runs the browser's commands   ·   ~/.config/Ladybird/vimrc changes them"),
            TitlesAreKeys::Yes);
        return;
    }
    case BrowserCommand::Argument::Layout: {
        struct Choice {
            QString name;
            QString description;
        };
        Choice const choices[] = {
            { QStringLiteral("vim"), QStringLiteral("Just the page, with the tabs in the status bar") },
            { QStringLiteral("top"), QStringLiteral("Tabs on top, with the toolbar under them") },
            { QStringLiteral("side"), QStringLiteral("Tabs down the side") },
            { QStringLiteral("sidebar"), QStringLiteral("Everything in the sidebar") },
        };
        auto needle = argument.trimmed();
        Vector<StatusBarRow> rows;
        for (auto const& choice : choices) {
            auto match = fuzzy_match(needle, choice.name);
            if (!match.has_value())
                continue;
            StatusBarRow row;
            row.title = choice.name;
            row.title_matches = match->positions;
            row.detail = choice.description;
            row.text = command_text + ' ' + choice.name;
            rows.append(AK::move(row));
        }
        show_rows(PanelContent::Completions, AK::move(rows), QStringLiteral("Layouts"), completion_footer());
        return;
    }
    case BrowserCommand::Argument::Container: {
        auto needle = argument.trimmed();
        Vector<StatusBarRow> rows;
        for (auto const& container : Containers::the().all()) {
            auto name = qstring_from_ak_string(container.name);
            auto match = fuzzy_match(needle, name);
            if (!needle.isEmpty() && !match.has_value() && !QString::number(container.id).startsWith(needle))
                continue;

            StatusBarRow row;
            row.title = name;
            if (match.has_value())
                row.title_matches = match->positions;
            row.detail = qformatted("Container {}", container.id);
            if (!container.color.is_empty())
                row.detail = qformatted("{}   ·   {}", row.detail, qstring_from_ak_string(container.color));
            row.icon = container_icon(container.color);
            row.text = command_text + ' ' + name;
            rows.append(AK::move(row));
        }
        show_rows(PanelContent::Completions, AK::move(rows), QStringLiteral("Containers"), completion_footer());
        return;
    }
    case BrowserCommand::Argument::None:
    case BrowserCommand::Argument::Text:
        hide_rows();
        return;
    }
}

// While keys toward a command are typed, the keys that may follow them are listed, as which-key does in editors.
void StatusBar::update_key_hints()
{
    if (m_command_line_open || m_panel_content == PanelContent::Completions) {
        m_key_hints_timer->stop();
        return;
    }

    auto* tab = m_tab && m_tab->is_loaded() ? m_tab.data() : nullptr;
    // NB: A count alone, as the 5 of 5j, leads to every key, so it brings up no hints.
    auto prefix = tab ? tab->vim_keys() : QString {};
    auto mode = tab ? tab->vim_mode() : WebView::VimKeysMode::Normal;

    if (!isVisible() || prefix.isEmpty() || mode == WebView::VimKeysMode::Hints) {
        m_key_hints_timer->stop();
        if (m_panel_content == PanelContent::KeyHints)
            hide_rows();
        return;
    }

    // NB: Wait briefly before opening so fast sequences like gg don't flash the panel.
    if (m_panel_content == PanelContent::KeyHints) {
        m_key_hints_timer->stop();
        show_key_hints();
        return;
    }
    m_key_hints_timer->start();
}

void StatusBar::show_key_hints()
{
    if (m_command_line_open || m_panel_content == PanelContent::Completions)
        return;

    auto* tab = m_tab && m_tab->is_loaded() ? m_tab.data() : nullptr;
    auto prefix = tab ? tab->vim_keys() : QString {};
    auto mode = tab ? tab->vim_mode() : WebView::VimKeysMode::Normal;

    if (!isVisible() || prefix.isEmpty() || mode == WebView::VimKeysMode::Hints) {
        if (m_panel_content == PanelContent::KeyHints)
            hide_rows();
        return;
    }

    Vector<StatusBarRow> rows;
    for (auto const& mapping : current_vim_config().mappings) {
        auto mapping_keys = qstring_from_ak_string(mapping.key);
        if (!mapping_keys.startsWith(prefix) || mapping_keys == prefix)
            continue;
        StatusBarRow row;
        row.title = mapping_keys;
        for (int i = 0; i < prefix.size(); ++i)
            row.title_matches.append(i);
        row.detail = qstring_from_ak_string(describe_vim_binding(mapping.value));
        rows.append(AK::move(row));
    }
    quick_sort(rows, [](auto const& a, auto const& b) { return a.title < b.title; });
    if (rows.is_empty()) {
        hide_rows();
        return;
    }
    auto typed = tab->vim_count() != 0 ? QString::number(tab->vim_count()) + prefix : prefix;
    show_rows(PanelContent::KeyHints, AK::move(rows), typed + QStringLiteral(" …"), QStringLiteral("Type a key to go on   ·   Esc cancel"));
}

void StatusBar::show_rows(PanelContent content, Vector<StatusBarRow> rows, QString header, QString footer, TitlesAreKeys titles_are_keys)
{
    m_rows = AK::move(rows);
    m_selected_row = {};
    if (m_rows.is_empty()) {
        hide_rows();
        return;
    }
    m_panel_content = content;
    auto rows_show_keys = content == PanelContent::KeyHints || titles_are_keys == TitlesAreKeys::Yes;
    m_panel->set_rows(m_rows, AK::move(header), AK::move(footer), content == PanelContent::Completions, rows_show_keys);
    position_panel();
    m_panel->show();
    m_panel->raise();
    set_suggestions_over_page(true);
}

void StatusBar::hide_rows()
{
    m_key_hints_timer->stop();
    m_rows.clear();
    m_selected_row = {};
    m_panel_content = PanelContent::None;
    m_panel->hide();
    set_suggestions_over_page(false);
    update();
}

void StatusBar::position_panel()
{
    if (!m_panel || m_panel_content == PanelContent::None)
        return;
    // NB: The panel stands right on the bar, from the window's leading edge.
    auto top_left = mapTo(&m_tab_widget, QPoint(0, 0));
    auto panel_width = min(width(), PANEL_MAX_WIDTH);
    auto panel_height = m_panel->preferred_height();
    m_panel->set_spans_bar(panel_width >= width());
    m_panel->setGeometry(top_left.x(), top_left.y() - panel_height, max(0, panel_width), panel_height);
    update();
}

void StatusBar::select_completion(int offset)
{
    if (m_panel_content != PanelContent::Completions || m_rows.is_empty())
        return;

    // NB: Stepping past either end comes back to the text as typed.
    auto count = static_cast<int>(m_rows.size());
    int index = m_selected_row.has_value() ? static_cast<int>(*m_selected_row) : -1;
    index += offset;
    if (index >= count)
        index = -1;
    else if (index < -1)
        index = count - 1;

    if (index < 0) {
        m_selected_row = {};
        m_panel->set_selected_row({});
        m_command_line->setText(m_typed_text);
        return;
    }

    m_selected_row = static_cast<size_t>(index);
    m_panel->set_selected_row(m_selected_row);
    m_command_line->setText(m_rows[index].text);
}

void StatusBar::run_command_line()
{
    if (m_search_mode) {
        // NB: The search stays, with its matches highlighted, for n and N to step through from the page.
        close_command_line();
        return;
    }

    auto text = m_command_line->text().trimmed();

    Optional<WebView::OmniboxDestinationKind> destination_kind;
    if (m_selected_row.has_value() && *m_selected_row < m_rows.size() && m_rows[*m_selected_row].text.trimmed() == text)
        destination_kind = m_rows[*m_selected_row].destination_kind;

    QPointer<Tab> tab = m_tab;
    close_command_line();
    if (text.isEmpty() || !tab || !tab->is_loaded())
        return;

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
    if (run_browser_command(*tab, command_name, ak_string_from_qstring(argument), count, destination_kind))
        return;

    // NB: Text that is no command, such as an address or words to search for, is opened as "open" would open it.
    run_browser_command(*tab, "open"sv, ak_string_from_qstring(text), 1);
}

void StatusBar::set_suggestions_over_page(bool over_page)
{
    // NB: Whatever presents the page above Qt's painting steps aside while the panel lies over it.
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
