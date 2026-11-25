/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibWebCommon/WebView/VimHints.h>

TEST_CASE(no_hints_for_no_targets)
{
    EXPECT(WebView::vim_hint_labels("ab"sv, 0).is_empty());
}

TEST_CASE(no_hints_for_a_single_character)
{
    EXPECT(WebView::vim_hint_labels("a"sv, 10).is_empty());
}

TEST_CASE(the_first_label_is_the_first_character)
{
    auto labels = WebView::vim_hint_labels("ab"sv, 1);
    EXPECT_EQ(labels.size(), 1u);
    EXPECT_EQ(labels[0], "a"_string);
}

TEST_CASE(one_label_per_target)
{
    auto labels = WebView::vim_hint_labels("ab"sv, 2);
    EXPECT_EQ(labels.size(), 2u);
    EXPECT_EQ(labels[0], "a"_string);
    EXPECT_EQ(labels[1], "b"_string);
}

TEST_CASE(labels_are_sorted_and_reversed)
{
    // NB: A label is typed from its last character to its first, so this is what the tree of labels comes to.
    auto labels = WebView::vim_hint_labels("ab"sv, 4);
    EXPECT_EQ(labels.size(), 4u);
    EXPECT_EQ(labels[0], "aa"_string);
    EXPECT_EQ(labels[1], "ba"_string);
    EXPECT_EQ(labels[2], "ab"_string);
    EXPECT_EQ(labels[3], "bb"_string);
}

TEST_CASE(labels_are_prefix_free)
{
    // NB: This is what lets a hint be typed without a key to say the label is complete: no label can be the start of
    //     another, so the first one that matches is the one meant.
    for (size_t count = 1; count <= 200; ++count) {
        auto labels = WebView::vim_hint_labels("sadfjklewcmpgh"sv, count);
        EXPECT_EQ(labels.size(), count);
        for (size_t i = 0; i < labels.size(); ++i) {
            EXPECT(!labels[i].is_empty());
            for (size_t j = 0; j < labels.size(); ++j) {
                if (i == j)
                    continue;
                EXPECT(!labels[i].starts_with_bytes(labels[j].bytes_as_string_view()));
            }
        }
    }
}

TEST_CASE(labels_use_only_the_hint_characters)
{
    auto labels = WebView::vim_hint_labels("abc"sv, 30);
    EXPECT_EQ(labels.size(), 30u);
    for (auto const& label : labels) {
        for (auto character : label.bytes_as_string_view()) {
            EXPECT("abc"sv.contains(character));
        }
    }
}
