/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/QuickSort.h>
#include <AK/StringBuilder.h>
#include <LibWebCommon/WebView/VimHints.h>

namespace WebView {

// Labels as Vimium makes them: as short as can be, and none the start of another, so a hint is typed without a
// terminating key. The tree of labels is walked breadth first, and the count's run of it is taken from where the
// shortest labels end.
Vector<String> vim_hint_labels(StringView characters, size_t count)
{
    Vector<String> labels;
    if (count == 0 || characters.length() < 2)
        return labels;

    Vector<String> hints { String {} };
    size_t offset = 0;
    while (hints.size() - offset < count || hints.size() == 1) {
        auto hint = hints[offset++];
        for (auto character : characters)
            hints.append(MUST(String::formatted("{}{}", character, hint)));
    }

    for (size_t i = offset; i < offset + count; ++i)
        labels.append(hints[i]);
    quick_sort(labels, [](auto const& a, auto const& b) { return a.bytes_as_string_view() < b.bytes_as_string_view(); });
    for (auto& label : labels) {
        auto bytes = label.bytes_as_string_view();
        StringBuilder reversed;
        for (size_t i = bytes.length(); i > 0; --i)
            reversed.append(bytes[i - 1]);
        label = reversed.to_string_without_validation();
    }
    return labels;
}

}
