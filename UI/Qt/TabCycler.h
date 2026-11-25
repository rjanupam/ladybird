/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <QObject>
#include <QPointer>
#include <UI/Qt/TabCycle.h>

class QTimer;

namespace Ladybird {

class BrowserWindow;
class Tab;
class TabSwitcherPopup;

// Ctrl+Tab switches between recently used tabs. While Ctrl is held, Tab steps to
// the tab used before the selected one, and Shift+Tab steps back toward the current
// tab. The selected tab becomes current once Ctrl is let go. A list of the tabs
// shows while Ctrl is held.
class TabCycler final : public QObject {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit TabCycler(BrowserWindow&);
    virtual ~TabCycler() override;

    // The window tells of every tab that becomes its current tab, and every tab opened in the background.
    void tab_activated(Tab&);
    void tab_opened_in_background(Tab&);

    void cycle(bool backwards);

private:
    virtual bool eventFilter(QObject*, QEvent*) override;

    Vector<Tab*> tabs_in_recently_used_order() const;

    // The popup's choices.
    void select(size_t index);
    void choose(size_t index);

    void prune_cycle_tabs();
    void show_popup();
    void finish();
    void stop();

    BrowserWindow& m_window;
    RecentTabOrder<QPointer<Tab>> m_recent_tabs;

    bool m_cycling { false };
    TabCycle<QPointer<Tab>> m_cycle;

    QTimer* m_show_popup_timer { nullptr };
    QPointer<TabSwitcherPopup> m_popup;
};

}
