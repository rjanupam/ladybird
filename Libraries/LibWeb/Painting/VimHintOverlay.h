/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/String.h>
#include <AK/Vector.h>
#include <LibWebCommon/PixelUnits.h>

namespace Web::Painting {

// The link hints of the vim keys, painted over the viewport: a label at the top left of each rectangle, with the first
// typed_length bytes of each label, which have been typed so far, dimmed.
struct VimHintOverlay {
    struct Hint {
        CSSPixelRect rect;
        String label;

        bool operator==(Hint const&) const = default;
    };
    Vector<Hint> hints;
    size_t typed_length { 0 };

    bool operator==(VimHintOverlay const&) const = default;
};

}
