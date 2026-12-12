/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/HashTable.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibCore/Timer.h>
#include <LibGC/Weak.h>
#include <LibGfx/Rect.h>
#include <LibWeb/Forward.h>
#include <LibWebCommon/Page/EventResult.h>
#include <LibWebCommon/Page/InputEvent.h>
#include <LibWebCommon/Page/PageId.h>
#include <LibWebCommon/PixelUnits.h>
#include <LibWebCommon/UIEvents/KeyCode.h>
#include <LibWebCommon/WebView/VimConfig.h>

namespace WebContent {

class ConnectionFromClient;

// Vim keys for the page, in the manner of Vimium, but in the engine: keys are read before the page sees them, so the
// page can't take them, and whether a key types text is known for the very key. Scrolling and link hints happen here,
// and the hints are painted over the page with it; commands for the browser go to the UI process.
//
// The keys are set by the vimrc (see WebView::VimConfig), which the Hub reads and sends. Keys are plain characters; a
// key with Ctrl, Alt or Super is never a vim key.
class VimMode {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit VimMode(ConnectionFromClient&);

    void set_config(StringView config);
    // The switch in Settings. A vimrc's "set enabled false" turns the keys off as well.
    void set_enabled_in_settings(bool);

    // Whether the key is used by the vim keys, and so not seen by the page.
    Optional<Web::EventResult> handle_key_event(Web::Page&, Web::KeyEvent const&);

    // A mouse press or a wheel turn ends the hints, which are for the page as it was.
    void handle_pointer_input(Web::Page&);

    // The page's tab is closed, and the keys it was typing go with it.
    void page_did_close(Web::PageId);

    // Moves the keys to the next frame of the page, or back to the page's own, as gf and gF do.
    void focus_frame(Web::Page&, bool main_frame, u32 count);

private:
    enum class Mode : u8 {
        Normal,
        // Every key goes to the page until Escape.
        Insert,
        // The next key goes to the page.
        PassNextKey,
        Hints,
    };

    enum class HintAction : u8 {
        Click,
        OpenInBackgroundTab,
        OpenInForegroundTab,
        CopyLinkUrl,
        FocusInput,
    };

    struct Hint {
        String label;
        GC::Weak<Web::DOM::Element> element;
        Web::CSSPixelPoint click_point;
        // In the viewport, as the hint is painted.
        Web::CSSPixelRect rect;
    };

    struct PageState {
        Mode mode { Mode::Normal };
        String pending_keys;
        u32 count { 0 };
        Vector<Hint> hints;
        String typed_hint;
        // The document the hints are painted over.
        GC::Weak<Web::DOM::Document> hint_document;
        // The document the keys last focused a text field in, as gi does, which is the user's doing.
        GC::Weak<Web::DOM::Document> document_focused_by_keys;
        HintAction hint_action { HintAction::Click };
        // Keys whose press was used, so their release is kept from the page too.
        HashTable<u8> consumed_keys;
        // The status the UI was last told of, so it is told only of changes.
        WebView::VimKeysMode reported_mode { WebView::VimKeysMode::Normal };
        u32 reported_count { 0 };
        String reported_keys;
    };

    using Binding = WebView::VimBinding;
    using Config = WebView::VimConfig;

    Optional<Web::EventResult> handle_key_down(Web::Page&, PageState&, Web::KeyEvent const&);
    Optional<Web::EventResult> handle_key_in_normal_mode(Web::Page&, PageState&, Web::KeyEvent const&, u32 character);
    Optional<Web::EventResult> handle_key_in_hint_mode(Web::Page&, PageState&, Optional<u32> character, bool is_backspace);

    void run_command(Web::Page&, PageState&, Binding const&, u32 count, Web::UIEvents::KeyCode key);
    void start_scroll_repeat(Web::Page&, Binding const&, u32 count, Web::UIEvents::KeyCode key);
    void stop_scroll_repeat();
    void focus_input(Web::Page&, u32 count);
    void choose_next_scroll_area(Web::Page&, u32 count);
    void follow_page_link(Web::Page&, bool forward);
    // Outlines the rectangle of the document's viewport for a moment, to show what the keys have moved to.
    void flash(Web::DOM::Document&, Web::CSSPixelRect, AK::Duration = AK::Duration::from_milliseconds(600));
    void flash_scroll_area(Web::Page&, Web::DOM::Element& area, size_t index, size_t count);

    void enter_hint_mode(Web::Page&, PageState&, HintAction);
    void exit_hint_mode(PageState&);
    void show_hints(PageState&);
    void activate_hint(Web::Page&, PageState&, Hint const&);

    void reset_pending(PageState&);
    // Tells the UI the page's mode and the keys typed toward a command, for its status bar.
    void report_status(Web::PageId, PageState&, bool focus_takes_text = false, bool is_excluded = false);
    void report_status(Web::Page&, PageState&);
    void report_all_statuses();
    void send_command(Web::Page&, StringView command, String argument, u32 count);

    bool is_excluded(Web::Page&) const;
    bool focus_was_taken_by_page(Web::Page&, PageState const&) const;
    // Whether the keys are typed into a text field, which the user focused rather than the page.
    bool keys_go_to_text_field(Web::Page&, PageState const&) const;
    void focus_for_user(Web::Page&, Web::DOM::Element&);
    bool is_enabled() const { return m_enabled_in_settings && m_config.enabled; }
    void reset_if_disabled();

    ConnectionFromClient& m_connection;
    Config m_config;
    // The vimrc the config was made from.
    Optional<String> m_user_config;
    bool m_enabled_in_settings { true };
    HashMap<Web::PageId, PageState> m_page_states;
    RefPtr<Core::Timer> m_scroll_repeat_timer;
    RefPtr<Core::Timer> m_flash_timer;
    GC::Weak<Web::DOM::Document> m_flash_document;
    GC::Weak<Web::Page> m_scroll_repeat_page;
    Binding m_scroll_repeat_binding;
    Web::UIEvents::KeyCode m_scroll_repeat_key {};
    u32 m_scroll_repeat_count { 1 };
    bool m_is_repeating_scroll { false };
};

}
