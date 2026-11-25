/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Optional.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <QPointer>
#include <QWidget>

class QMouseEvent;
class QPaintEvent;

namespace Ladybird {

class Tab;

// The list of tabs to choose from while Ctrl is held. It is a window of its own, as the page can be in a native window
// above the browser window's widgets. It takes clicks but never the keyboard, so letting go of Ctrl still reaches the
// browser window.
class TabSwitcherPopup final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit TabSwitcherPopup(QWidget* parent);

    void set_tabs(Vector<QPointer<Tab>> const& tabs, size_t selected);
    void set_selected(size_t selected);
    void relayout();

    // A row that the mouse is over, and a row that is clicked.
    Function<void(size_t)> on_select;
    Function<void(size_t)> on_choose;

protected:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void mousePressEvent(QMouseEvent*) override;

private:
    Optional<size_t> index_at(QPoint position) const;
    void ensure_selected_visible();

    Vector<QPointer<Tab>> m_tabs;
    size_t m_selected { 0 };
    int m_first_visible_row { 0 };
};

}
