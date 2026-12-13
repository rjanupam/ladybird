/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Assertions.h>
#include <AK/Optional.h>
#include <AK/Vector.h>

namespace Ladybird {

// The tabs of one Ctrl+Tab cycle, in the order they are cycled through, and the one that is selected.
//
// The cycle holds handles rather than tabs, so that its arithmetic can be tested without a window: the window gives it
// QPointer<Tab>, and a test can give it anything it can compare and remove.
template<typename Handle>
class TabCycle {
public:
    void start(Vector<Handle> tabs)
    {
        m_tabs = move(tabs);
        m_selected = 0;
    }

    void clear()
    {
        m_tabs.clear();
        m_selected = 0;
    }

    Vector<Handle> const& tabs() const { return m_tabs; }
    size_t size() const { return m_tabs.size(); }
    size_t selected_index() const { return m_selected; }
    Handle const& selected() const
    {
        VERIFY(!m_tabs.is_empty());
        return m_tabs[m_selected];
    }

    void advance(bool backwards)
    {
        VERIFY(!m_tabs.is_empty());
        m_selected = backwards ? (m_selected + m_tabs.size() - 1) % m_tabs.size() : (m_selected + 1) % m_tabs.size();
    }

    void select(size_t index)
    {
        if (index < m_tabs.size())
            m_selected = index;
    }

    // Drops the handles the predicate says are gone. The selection stays on the same handle when it can, and moves to
    // the one after it otherwise.
    template<typename Predicate>
    void remove_if(Predicate&& is_gone)
    {
        for (size_t index = m_tabs.size(); index > 0; --index) {
            if (!is_gone(m_tabs[index - 1]))
                continue;
            m_tabs.remove(index - 1);
            if (index - 1 < m_selected)
                --m_selected;
        }
        if (m_selected >= m_tabs.size())
            m_selected = 0;
    }

private:
    Vector<Handle> m_tabs;
    size_t m_selected { 0 };
};

// The recently used order of tabs in a window. A tab that becomes current goes to the front; a tab opened in the
// background goes right after the current tab, so Ctrl+Tab reaches it first rather than at the end of the tab strip.
template<typename Handle>
class RecentTabOrder {
public:
    void activate(Handle tab)
    {
        m_tabs.remove_all_matching([&](auto const& entry) { return entry == tab; });
        m_tabs.prepend(move(tab));
    }

    void open_in_background(Handle tab, Optional<Handle> current_tab)
    {
        m_tabs.remove_all_matching([&](auto const& entry) { return entry == tab; });
        if (current_tab.has_value() && *current_tab != tab) {
            if (m_tabs.is_empty() || m_tabs[0] != *current_tab)
                m_tabs.prepend(*current_tab);
            m_tabs.insert(1, move(tab));
        } else {
            m_tabs.prepend(move(tab));
        }
    }

    template<typename Predicate>
    void remove_if(Predicate&& is_gone)
    {
        m_tabs.remove_all_matching(forward<Predicate>(is_gone));
    }

    Vector<Handle> const& tabs() const { return m_tabs; }

private:
    Vector<Handle> m_tabs;
};

}
