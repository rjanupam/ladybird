/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/TabCycle.h>

using namespace Ladybird;

TEST_CASE(advancing_walks_the_tabs_and_wraps_around)
{
    TabCycle<int> cycle;
    cycle.start({ 1, 2, 3 });

    EXPECT_EQ(cycle.selected(), 1);

    cycle.advance(false);
    EXPECT_EQ(cycle.selected(), 2);
    cycle.advance(false);
    EXPECT_EQ(cycle.selected(), 3);
    cycle.advance(false);
    EXPECT_EQ(cycle.selected(), 1);

    cycle.advance(true);
    EXPECT_EQ(cycle.selected(), 3);
}

TEST_CASE(selecting_a_tab_out_of_range_does_nothing)
{
    TabCycle<int> cycle;
    cycle.start({ 1, 2 });

    cycle.select(5);
    EXPECT_EQ(cycle.selected(), 1);

    cycle.select(1);
    EXPECT_EQ(cycle.selected(), 2);
}

TEST_CASE(removing_a_tab_before_the_selection_keeps_it)
{
    TabCycle<int> cycle;
    cycle.start({ 1, 2, 3 });
    cycle.select(2);

    cycle.remove_if([](int const& tab) { return tab == 1; });

    EXPECT_EQ(cycle.size(), 2u);
    EXPECT_EQ(cycle.selected(), 3);
}

TEST_CASE(removing_the_selected_tab_selects_the_next_one)
{
    TabCycle<int> cycle;
    cycle.start({ 1, 2, 3 });
    cycle.select(1);

    cycle.remove_if([](int const& tab) { return tab == 2; });

    EXPECT_EQ(cycle.size(), 2u);
    EXPECT_EQ(cycle.selected(), 3);
}

TEST_CASE(removing_the_last_tab_wraps_the_selection_around)
{
    TabCycle<int> cycle;
    cycle.start({ 1, 2, 3 });
    cycle.select(2);

    cycle.remove_if([](int const& tab) { return tab == 3; });

    EXPECT_EQ(cycle.selected(), 1);
}

TEST_CASE(removing_every_tab_empties_the_cycle)
{
    TabCycle<int> cycle;
    cycle.start({ 1, 2 });

    cycle.remove_if([](int const&) { return true; });

    EXPECT_EQ(cycle.size(), 0u);
}

TEST_CASE(background_opened_tab_follows_the_current_tab)
{
    RecentTabOrder<int> order;
    order.activate(2);
    order.activate(1);

    order.open_in_background(3, 1);
    EXPECT_EQ(order.tabs(), (Vector<int> { 1, 3, 2 }));

    order.open_in_background(4, 1);
    EXPECT_EQ(order.tabs(), (Vector<int> { 1, 4, 3, 2 }));

    order.activate(3);
    EXPECT_EQ(order.tabs(), (Vector<int> { 3, 1, 4, 2 }));
}

TEST_CASE(background_opened_tab_puts_untracked_current_tab_first)
{
    RecentTabOrder<int> order;
    order.open_in_background(2, 1);
    EXPECT_EQ(order.tabs(), (Vector<int> { 1, 2 }));
}
