/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <LibWebCommon/Export.h>

namespace WebView {

// The labels the vim keys paint over the page's links, as Vimium makes them: as short as can be, and sorted. A label is
// typed from its last character to its first, so the hint that is painted as "ba" is typed "ab".
WEBCOMMON_API Vector<String> vim_hint_labels(StringView characters, size_t count);

}
