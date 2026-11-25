/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebView/Application.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <UI/Qt/TabCycle.h>
#include <UI/Qt/TabCycler.h>
#include <UI/Qt/TabSwitcherPopup.h>

#include <QAction>
#include <QApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QTimer>
#include <QWindow>

namespace Ladybird {

// How long Ctrl is held after the first Tab before the list shows, so that a quick Ctrl+Tab just switches.
static constexpr int SHOW_POPUP_DELAY_MS = 150;

TabCycler::TabCycler(BrowserWindow& window)
    : QObject(&window)
    , m_window(window)
{
    auto* next_action = new QAction(&window);
    next_action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab));
    QObject::connect(next_action, &QAction::triggered, this, [this] { cycle(false); });
    window.addAction(next_action);

    auto* previous_action = new QAction(&window);
    previous_action->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab));
    QObject::connect(previous_action, &QAction::triggered, this, [this] { cycle(true); });
    window.addAction(previous_action);

    m_show_popup_timer = new QTimer(this);
    m_show_popup_timer->setSingleShot(true);
    m_show_popup_timer->setInterval(SHOW_POPUP_DELAY_MS);
    QObject::connect(m_show_popup_timer, &QTimer::timeout, this, [this] { show_popup(); });
}

TabCycler::~TabCycler()
{
    if (m_cycling)
        qApp->removeEventFilter(this);
}

void TabCycler::tab_activated(Tab& tab)
{
    // A tab chosen some other way, such as with the mouse, ends the cycle.
    if (m_cycling)
        stop();

    m_recent_tabs.remove_if([](auto const& entry) { return !entry; });
    m_recent_tabs.activate(&tab);
}

void TabCycler::tab_opened_in_background(Tab& tab)
{
    m_recent_tabs.remove_if([](auto const& entry) { return !entry; });
    Optional<QPointer<Tab>> current;
    if (auto* current_tab = m_window.current_tab())
        current = current_tab;
    m_recent_tabs.open_in_background(&tab, current);
}

Vector<Tab*> TabCycler::tabs_in_recently_used_order() const
{
    Vector<Tab*> tabs;
    auto add = [&](Tab* tab) {
        if (tab && m_window.tab_index(tab) >= 0 && !tabs.contains_slow(tab))
            tabs.append(tab);
    };

    add(m_window.current_tab());
    for (auto const& tab : m_recent_tabs.tabs())
        add(tab.data());
    // Tabs that were never used, such as ones opened in the background at startup, come last, in the order of the tab strip.
    for (int index = 0; index < m_window.tab_count(); ++index)
        add(m_window.tab_at(index));
    return tabs;
}

void TabCycler::cycle(bool backwards)
{
    if (!Application::settings().tab_settings().cycle_tabs_in_recently_used_order) {
        if (backwards)
            m_window.open_previous_tab();
        else
            m_window.open_next_tab();
        return;
    }

    if (!m_cycling) {
        auto tabs = tabs_in_recently_used_order();
        if (tabs.size() < 2)
            return;

        Vector<QPointer<Tab>> handles;
        handles.ensure_capacity(tabs.size());
        for (auto* tab : tabs)
            handles.append(tab);

        m_cycle.start(move(handles));
        m_cycling = true;
        qApp->installEventFilter(this);
        m_show_popup_timer->start();
    } else {
        prune_cycle_tabs();
        if (m_cycle.size() < 2) {
            stop();
            return;
        }
    }

    m_cycle.advance(backwards);
    if (m_popup && m_popup->isVisible())
        m_popup->set_selected(m_cycle.selected_index());

    // Without Ctrl held, there is nothing to wait for.
    if (!(QGuiApplication::keyboardModifiers() & Qt::ControlModifier))
        finish();
}

void TabCycler::select(size_t index)
{
    if (!m_cycling)
        return;
    m_cycle.select(index);
    if (m_popup)
        m_popup->set_selected(m_cycle.selected_index());
}

void TabCycler::choose(size_t index)
{
    if (!m_cycling || index >= m_cycle.size())
        return;
    m_cycle.select(index);
    finish();
}

void TabCycler::prune_cycle_tabs()
{
    m_cycle.remove_if([&](QPointer<Tab> const& tab) {
        return !tab || m_window.tab_index(tab.data()) < 0;
    });
}

void TabCycler::show_popup()
{
    if (!m_cycling)
        return;
    prune_cycle_tabs();
    if (m_cycle.size() < 2)
        return;

    if (!m_popup) {
        m_popup = new TabSwitcherPopup(&m_window);
        m_popup->on_select = [this](size_t index) { select(index); };
        m_popup->on_choose = [this](size_t index) { choose(index); };
    }
    m_popup->set_tabs(m_cycle.tabs(), m_cycle.selected_index());
    m_popup->show();
    m_popup->raise();
}

void TabCycler::finish()
{
    if (!m_cycling)
        return;

    prune_cycle_tabs();
    QPointer<Tab> chosen;
    if (m_cycle.size() > 0)
        chosen = m_cycle.selected();
    stop();

    // NB: The window tells of the tab it makes current, which moves it to the front of the order. The current tab is
    //     already there.
    if (chosen && chosen.data() != m_window.current_tab())
        m_window.tab_widget().set_current_tab(chosen.data());
}

void TabCycler::stop()
{
    m_cycling = false;
    qApp->removeEventFilter(this);
    m_show_popup_timer->stop();
    m_cycle.clear();
    if (m_popup)
        m_popup->hide();
}

bool TabCycler::eventFilter(QObject* object, QEvent* event)
{
    if (!m_cycling)
        return false;

    switch (event->type()) {
    case QEvent::KeyPress: {
        auto const& key_event = static_cast<QKeyEvent const&>(*event);
        auto key = key_event.key();
        if (key == Qt::Key_Escape) {
            stop();
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            finish();
            return true;
        }
        // Tab and Shift+Tab with Ctrl held go to the shortcuts, which move the selection.
        if (!(key_event.modifiers() & Qt::ControlModifier) && key != Qt::Key_Control)
            finish();
        return false;
    }
    case QEvent::KeyRelease: {
        auto const& key_event = static_cast<QKeyEvent const&>(*event);
        if (key_event.key() == Qt::Key_Control)
            finish();
        return false;
    }
    case QEvent::MouseButtonPress:
        // The popup's own clicks choose a tab, and a click anywhere else takes the tab that is selected.
        if (m_popup && (object == m_popup.data() || object == m_popup->windowHandle()))
            return false;
        finish();
        return false;
    case QEvent::WindowDeactivate:
        // NB: A window that loses the keyboard, such as to Alt+Tab, never hears Ctrl let go.
        if (object == &m_window)
            finish();
        return false;
    case QEvent::ApplicationStateChange:
        if (QGuiApplication::applicationState() != Qt::ApplicationActive)
            finish();
        return false;
    case QEvent::Move:
    case QEvent::Resize:
        if (object == &m_window && m_popup && m_popup->isVisible())
            m_popup->relayout();
        return false;
    default:
        return false;
    }
}

}
