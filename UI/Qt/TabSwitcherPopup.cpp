/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StdLibExtras.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabSwitcherPopup.h>

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>

namespace Ladybird {

using namespace ChromeStyle;

static constexpr int ROW_HEIGHT = 32;
static constexpr int PADDING = 6;
static constexpr int ICON_SIZE = 16;
static constexpr int MAXIMUM_VISIBLE_ROWS = 12;

TabSwitcherPopup::TabSwitcherPopup(QWidget* parent)
    : QWidget(parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
}

void TabSwitcherPopup::set_tabs(Vector<QPointer<Tab>> const& tabs, size_t selected)
{
    m_tabs = tabs;
    m_selected = selected;
    m_first_visible_row = 0;
    relayout();
    ensure_selected_visible();
    update();
}

void TabSwitcherPopup::set_selected(size_t selected)
{
    m_selected = selected;
    ensure_selected_visible();
    update();
}

void TabSwitcherPopup::relayout()
{
    auto* parent = parentWidget();
    if (!parent)
        return;

    auto visible_rows = min<int>(m_tabs.size(), MAXIMUM_VISIBLE_ROWS);
    auto width = min(max(parent->width() / 2, 360), min(600, parent->width() - 32));
    auto height = visible_rows * ROW_HEIGHT + PADDING * 2;
    auto x = (parent->width() - width) / 2;
    auto y = max(16, (parent->height() - height) / 3);
    setGeometry(QRect { parent->mapToGlobal(QPoint { x, y }), QSize { width, height } });
}

void TabSwitcherPopup::paintEvent(QPaintEvent*)
{
    // NB: A row is a favicon and a title, without the tab strip's close button and indicators; the strip lays its rows
    //     out for clicks, and this list only shows them while Ctrl is held.
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    auto const& palette = this->palette();
    QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(chrome_border(palette), 1));
    painter.setBrush(chrome_surface(palette));
    painter.drawRoundedRect(frame, 10, 10);

    auto title_font = font();
    QFontMetrics metrics(title_font);
    painter.setFont(title_font);

    auto visible_rows = min<int>(m_tabs.size(), MAXIMUM_VISIBLE_ROWS);
    for (int row = 0; row < visible_rows; ++row) {
        auto index = static_cast<size_t>(m_first_visible_row + row);
        if (index >= m_tabs.size())
            break;

        QRect row_rect { PADDING, PADDING + row * ROW_HEIGHT, width() - PADDING * 2, ROW_HEIGHT };
        if (index == m_selected) {
            auto highlight = chrome_accent();
            highlight.setAlpha(is_dark(palette) ? 90 : 60);
            painter.setPen(Qt::NoPen);
            painter.setBrush(highlight);
            painter.drawRoundedRect(QRectF(row_rect).adjusted(0, 1, 0, -1), 6, 6);
        }

        auto* tab = m_tabs[index].data();
        int text_x = row_rect.x() + 10;
        if (tab && !tab->favicon().isNull()) {
            QRect icon_rect { text_x, row_rect.center().y() - ICON_SIZE / 2 + 1, ICON_SIZE, ICON_SIZE };
            tab->favicon().paint(&painter, icon_rect);
        }
        text_x += ICON_SIZE + 10;

        QString title;
        if (!tab)
            title = QStringLiteral("Closed tab");
        else if (title = tab->title(); title.isEmpty())
            title = QStringLiteral("New Tab");

        painter.setPen(tab ? chrome_text(palette) : chrome_muted_text(palette));
        auto available_width = row_rect.right() - text_x - 10;
        auto elided = metrics.elidedText(title, Qt::ElideRight, available_width);
        painter.drawText(QRect { text_x, row_rect.y(), available_width, row_rect.height() }, Qt::AlignVCenter | Qt::AlignLeft, elided);
    }
}

void TabSwitcherPopup::mouseMoveEvent(QMouseEvent* event)
{
    if (auto index = index_at(event->position().toPoint()); index.has_value() && *index != m_selected)
        on_select(*index);
}

void TabSwitcherPopup::mousePressEvent(QMouseEvent* event)
{
    if (auto index = index_at(event->position().toPoint()); index.has_value())
        on_choose(*index);
}

Optional<size_t> TabSwitcherPopup::index_at(QPoint position) const
{
    auto row = (position.y() - PADDING) / ROW_HEIGHT;
    if (position.y() < PADDING || row < 0 || row >= MAXIMUM_VISIBLE_ROWS)
        return {};
    auto index = static_cast<size_t>(m_first_visible_row + row);
    if (index >= m_tabs.size())
        return {};
    return index;
}

void TabSwitcherPopup::ensure_selected_visible()
{
    auto selected = static_cast<int>(m_selected);
    if (selected < m_first_visible_row)
        m_first_visible_row = selected;
    else if (selected >= m_first_visible_row + MAXIMUM_VISIBLE_ROWS)
        m_first_visible_row = selected - MAXIMUM_VISIBLE_ROWS + 1;
}

}
