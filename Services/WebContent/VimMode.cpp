/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/CharacterTypes.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Timer.h>
#include <LibURL/Parser.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/Element.h>
#include <LibWeb/DOM/ShadowRoot.h>
#include <LibWeb/HTML/AttributeNames.h>
#include <LibWeb/HTML/HTMLAnchorElement.h>
#include <LibWeb/HTML/HTMLBodyElement.h>
#include <LibWeb/HTML/HTMLButtonElement.h>
#include <LibWeb/HTML/HTMLHtmlElement.h>
#include <LibWeb/HTML/HTMLInputElement.h>
#include <LibWeb/HTML/HTMLSelectElement.h>
#include <LibWeb/HTML/HTMLTextAreaElement.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/HTML/NavigableContainer.h>
#include <LibWeb/HTML/Window.h>
#include <LibWeb/Page/EventHandler.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Painting/VimHintOverlay.h>
#include <LibWeb/PointerLock/PointerLock.h>
#include <LibWeb/TraversalDecision.h>
#include <LibWeb/UIEvents/EventNames.h>
#include <LibWebCommon/UIEvents/MouseButton.h>
#include <LibWebCommon/WebView/VimHints.h>
#include <WebContent/ConnectionFromClient.h>
#include <WebContent/VimMode.h>

namespace WebContent {

static bool focus_takes_text(Web::Page& page);
static bool pointer_is_locked(Web::Page const& page);

static Web::CSSPixelRect bounding_client_rect(Web::DOM::Element const& element)
{
    Web::CSSPixelRect rect;
    Web::DOM::RustFFI::rust_dom_element_bounding_client_rect(&element, &rect);
    return rect;
}

VimMode::VimMode(ConnectionFromClient& connection)
    : m_connection(connection)
{
    m_scroll_repeat_timer = Core::Timer::create_repeating(AK::Duration::from_milliseconds(50), [this] {
        if (!m_is_repeating_scroll || !is_enabled())
            return;
        auto page = m_scroll_repeat_page.ptr();
        if (!page)
            return stop_scroll_repeat();
        auto state = m_page_states.get(page->client().id());
        // NB: A key held as the window loses focus is never released here, so losing focus ends the repeat.
        if (!page->client().has_focus()) {
            if (state.has_value())
                state->consumed_keys.clear();
            return stop_scroll_repeat();
        }
        if (!state.has_value() || state->mode != Mode::Normal || is_excluded(*page) || focus_takes_text(*page) || pointer_is_locked(*page))
            return stop_scroll_repeat();
        run_command(*page, state.value(), m_scroll_repeat_binding, m_scroll_repeat_count, m_scroll_repeat_key);
    });
    m_flash_timer = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(600), [this] {
        auto document = m_flash_document.ptr();
        m_flash_document = nullptr;
        if (!document || !document->vim_hint_overlay().has_value())
            return;
        auto overlay = document->vim_hint_overlay().value();
        overlay.highlight = {};
        if (overlay.hints.is_empty())
            document->set_vim_hint_overlay({});
        else
            document->set_vim_hint_overlay(move(overlay));
    });
    set_config({});
}

void VimMode::set_config(StringView user_config)
{
    // NB: Each new page is sent the config, which is mostly the one in use.
    if (m_user_config.has_value() && m_user_config->bytes_as_string_view() == user_config)
        return;
    m_user_config = MUST(String::from_utf8(user_config));

    stop_scroll_repeat();
    m_config = Config::parse(user_config);
    reset_if_disabled();
    report_all_statuses();
}

void VimMode::set_enabled_in_settings(bool enabled)
{
    if (m_enabled_in_settings == enabled)
        return;
    m_enabled_in_settings = enabled;
    stop_scroll_repeat();
    reset_if_disabled();
    report_all_statuses();
}

// NB: Hints shown when the keys are turned off would stay painted, as no key reaches them to end them.
void VimMode::reset_if_disabled()
{
    if (is_enabled())
        return;
    for (auto& it : m_page_states) {
        if (it.value.mode == Mode::Hints)
            exit_hint_mode(it.value);
        it.value.mode = Mode::Normal;
        reset_pending(it.value);
    }
}

// Keys

static GC::Ptr<Web::HTML::LocalNavigable> navigable_for_keys(Web::Page& page)
{
    if (auto navigable = page.hosted_focused_navigable())
        return navigable;
    if (page.has_local_traversable())
        return page.local_traversable();
    return nullptr;
}

// NB: A page that locked the pointer, as a game does, takes every key for itself, such as x, which would close its tab.
static bool pointer_is_locked(Web::Page const& page)
{
    return Web::PointerLock::pointer_lock_target(page).ptr() != nullptr;
}

// Whether keys typed into the input write into it. Checkboxes, radio buttons, buttons and such only take a key or two.
static bool input_takes_text(Web::HTML::HTMLInputElement const& input)
{
    auto type = input.get_attribute(Web::HTML::AttributeNames::type);
    if (!type.has_value())
        return true;
    auto type_name = type->to_utf8().to_ascii_lowercase();
    static constexpr Array types_without_text { "checkbox"sv, "radio"sv, "button"sv, "submit"sv, "reset"sv, "image"sv,
        "file"sv, "color"sv, "range"sv, "hidden"sv };
    for (auto type_without_text : types_without_text) {
        if (type_name == type_without_text)
            return false;
    }
    return true;
}

// Whether the focused element takes the keys typed into it.
static bool focus_takes_text(Web::Page& page)
{
    auto navigable = navigable_for_keys(page);
    if (!navigable)
        return false;
    auto document = navigable->active_document();
    if (!document)
        return false;
    auto focused_area = document->focused_area();
    if (!focused_area)
        return false;
    if (focused_area->is_editable_or_editing_host())
        return true;
    if (auto* input = as_if<Web::HTML::HTMLInputElement>(*focused_area))
        return input_takes_text(*input);
    return is<Web::HTML::HTMLTextAreaElement>(*focused_area) || is<Web::HTML::HTMLSelectElement>(*focused_area);
}

// A text field focused while the user has neither clicked nor typed on its page, nor chosen it with the keys, was
// focused by the page itself. The page's first user input gives its window sticky activation.
bool VimMode::focus_was_taken_by_page(Web::Page& page, PageState const& state) const
{
    if (!focus_takes_text(page))
        return false;
    auto navigable = navigable_for_keys(page);
    auto document = navigable ? navigable->active_document() : nullptr;
    if (!document || state.document_focused_by_keys == document)
        return false;
    auto window = document->window();
    return window && !window->has_sticky_activation();
}

bool VimMode::keys_go_to_text_field(Web::Page& page, PageState const& state) const
{
    return focus_takes_text(page) && !focus_was_taken_by_page(page, state);
}

// The keys focus the element for the user, as gi does, so it is no field the page took the focus to.
void VimMode::focus_for_user(Web::Page& page, Web::DOM::Element& element)
{
    if (auto state = m_page_states.get(page.client().id()); state.has_value())
        state->document_focused_by_keys = element.document();
    element.document().run_focusing_steps(element);
}

bool VimMode::is_excluded(Web::Page& page) const
{
    if (m_config.excluded_url_patterns.is_empty())
        return false;
    auto navigable = navigable_for_keys(page);
    if (!navigable || !navigable->active_document())
        return false;
    auto url = navigable->active_document()->url().serialize();
    for (auto const& pattern : m_config.excluded_url_patterns) {
        if (url.bytes_as_string_view().matches(pattern, CaseSensitivity::CaseInsensitive))
            return true;
    }
    return false;
}

Optional<Web::EventResult> VimMode::handle_key_event(Web::Page& page, Web::KeyEvent const& event)
{
    if (!is_enabled())
        return {};

    auto& state = m_page_states.ensure(page.client().id());

    if (event.type == Web::KeyEvent::Type::KeyUp) {
        if (event.repeat && m_is_repeating_scroll && event.key == m_scroll_repeat_key)
            return Web::EventResult::Handled;
        if (!event.repeat && m_is_repeating_scroll && event.key == m_scroll_repeat_key)
            stop_scroll_repeat();
        if (!state.consumed_keys.remove(event.key))
            return {};
        if (!m_is_repeating_scroll) {
            if (auto navigable = navigable_for_keys(page))
                navigable->release_held_scroll_key();
        }
        return Web::EventResult::Handled;
    }

    if (event.repeat && m_is_repeating_scroll && event.key == m_scroll_repeat_key)
        return Web::EventResult::Handled;

    // NB: A key released after the lock is still kept from the page if its press was used, above.
    if (pointer_is_locked(page)) {
        if (state.mode == Mode::Hints)
            exit_hint_mode(state);
        reset_pending(state);
        report_status(page, state);
        return {};
    }

    auto result = handle_key_down(page, state, event);
    if (result.has_value())
        state.consumed_keys.set(event.key);
    // NB: The key may have been run as a command that closed the page's tab, and the state with it.
    if (auto current_state = m_page_states.get(page.client().id()); current_state.has_value())
        report_status(page, current_state.value());
    return result;
}

void VimMode::handle_pointer_input(Web::Page& page)
{
    if (auto state = m_page_states.get(page.client().id()); state.has_value() && state->mode == Mode::Hints)
        exit_hint_mode(state.value());

    // NB: The press may focus a text field or leave one, which the status shows. The press is handled after this.
    Core::deferred_invoke([this, weak_page = GC::Weak<Web::Page> { page }] {
        auto page = weak_page.ptr();
        if (!page)
            return;
        if (auto state = m_page_states.get(page->client().id()); state.has_value())
            report_status(*page, state.value());
    });
}

static WebView::VimKeysMode mode_for_status(bool enabled, bool excluded, bool focus_takes_text, auto mode)
{
    using Mode = decltype(mode);
    using WebView::VimKeysMode;
    if (!enabled || excluded)
        return VimKeysMode::Off;
    switch (mode) {
    case Mode::Normal:
        return focus_takes_text ? VimKeysMode::Insert : VimKeysMode::Normal;
    case Mode::Insert:
        return VimKeysMode::Insert;
    case Mode::PassNextKey:
        return VimKeysMode::PassNextKey;
    case Mode::Hints:
        return VimKeysMode::Hints;
    }
    VERIFY_NOT_REACHED();
}

void VimMode::report_status(Web::PageId page_id, PageState& state, bool focus_takes_text, bool is_excluded)
{
    auto mode = mode_for_status(is_enabled(), is_excluded, focus_takes_text, state.mode);
    auto count = state.mode == Mode::Hints ? 0 : state.count;
    auto const& keys = state.mode == Mode::Hints ? state.typed_hint : state.pending_keys;

    if (mode == state.reported_mode && count == state.reported_count && keys == state.reported_keys)
        return;
    state.reported_mode = mode;
    state.reported_count = count;
    state.reported_keys = keys;
    m_connection.async_did_change_vim_status(page_id, mode, count, keys);
}

void VimMode::report_status(Web::Page& page, PageState& state)
{
    report_status(page.client().id(), state, keys_go_to_text_field(page, state), is_excluded(page));
}

void VimMode::report_all_statuses()
{
    for (auto& it : m_page_states)
        report_status(it.key, it.value);
}

void VimMode::page_did_close(Web::PageId page_id)
{
    // NB: The hints are painted over the page that is going away, and nothing is left to type at them.
    if (auto state = m_page_states.get(page_id); state.has_value() && state->mode == Mode::Hints)
        exit_hint_mode(state.value());
    m_page_states.remove(page_id);
}

Optional<Web::EventResult> VimMode::handle_key_down(Web::Page& page, PageState& state, Web::KeyEvent const& event)
{
    using namespace Web::UIEvents;

    // NB: The vim keys are plain characters, Escape and Backspace. A key with Ctrl, Alt or Super, a modifier on its own,
    //     and any other key without a character, are the page's.
    if (event.modifiers & (Mod_Ctrl | Mod_Alt | Mod_Super))
        return {};
    bool is_escape = event.key == Key_Escape;
    bool is_backspace = event.key == Key_Backspace;
    Optional<u32> character;
    if (!is_escape && !is_backspace && event.code_point > ' ' && event.code_point != 0x7f)
        character = event.code_point;
    if (!character.has_value() && !is_escape && !is_backspace)
        return {};

    if (state.mode == Mode::Hints)
        return handle_key_in_hint_mode(page, state, character, is_backspace);

    if (state.mode == Mode::Insert) {
        if (!is_escape)
            return {};
        state.mode = Mode::Normal;
        return Web::EventResult::Handled;
    }

    if (state.mode == Mode::PassNextKey) {
        state.mode = Mode::Normal;
        return {};
    }

    if (is_excluded(page))
        return {};

    // NB: The page focused a text field itself, as many do on load, before the user did anything on it. The field
    //     gives the focus back, so the key is a vim key, as the user who has not chosen the field expects.
    if (focus_was_taken_by_page(page, state)) {
        if (auto navigable = navigable_for_keys(page); navigable && navigable->active_document()) {
            if (auto focused_area = navigable->active_document()->focused_area())
                navigable->active_document()->run_unfocusing_steps(*focused_area);
        }
    }

    // Keys typed into a text field are the field's. Escape leaves the field, so the keys work again.
    if (focus_takes_text(page)) {
        if (!is_escape)
            return {};
        reset_pending(state);
        if (auto navigable = navigable_for_keys(page); navigable && navigable->active_document()) {
            if (auto focused_area = navigable->active_document()->focused_area())
                navigable->active_document()->run_unfocusing_steps(*focused_area);
        }
        return Web::EventResult::Handled;
    }

    if (!character.has_value()) {
        // NB: With nothing typed toward a command, Escape is the page's, to close its dialogs and such.
        bool had_pending = !state.pending_keys.is_empty() || state.count != 0;
        reset_pending(state);
        if (is_escape && had_pending)
            return Web::EventResult::Handled;
        return {};
    }

    return handle_key_in_normal_mode(page, state, event, *character);
}

Optional<Web::EventResult> VimMode::handle_key_in_normal_mode(Web::Page& page, PageState& state, Web::KeyEvent const& event, u32 character)
{
    auto key = String::from_code_point(character);

    // A count before a command, such as the 5 of 5j.
    if (state.pending_keys.is_empty() && is_ascii_digit(character) && (character != '0' || state.count != 0) && !m_config.mappings.contains(key)) {
        state.count = min(state.count * 10 + (character - '0'), 9999u);
        return Web::EventResult::Handled;
    }

    auto keys = MUST(String::formatted("{}{}", state.pending_keys, key));

    if (auto binding = m_config.mappings.get(keys); binding.has_value()) {
        auto count = max(state.count, 1u);
        auto binding_to_run = *binding;
        reset_pending(state);
        run_command(page, state, binding_to_run, count, event.key);
        if (auto const* command = WebView::find_vim_engine_command(binding_to_run.command); !event.repeat && command
            && (command->command == WebView::VimEngineCommand::ScrollDown || command->command == WebView::VimEngineCommand::ScrollUp))
            start_scroll_repeat(page, binding_to_run, count, event.key);
        return Web::EventResult::Handled;
    }

    if (m_config.prefixes.contains(keys)) {
        state.pending_keys = move(keys);
        return Web::EventResult::Handled;
    }

    // The keys lead to no command. The last of them may start one of its own.
    bool had_earlier_keys = !state.pending_keys.is_empty();
    reset_pending(state);
    if (had_earlier_keys)
        return handle_key_in_normal_mode(page, state, event, character);
    return {};
}

void VimMode::reset_pending(PageState& state)
{
    state.pending_keys = {};
    state.count = 0;
}

void VimMode::start_scroll_repeat(Web::Page& page, Binding const& binding, u32 count, Web::UIEvents::KeyCode key)
{
    m_scroll_repeat_page = page;
    m_scroll_repeat_binding = binding;
    m_scroll_repeat_count = count;
    m_scroll_repeat_key = key;
    m_is_repeating_scroll = true;
    m_scroll_repeat_timer->start();
}

void VimMode::stop_scroll_repeat()
{
    m_is_repeating_scroll = false;
    m_scroll_repeat_page = nullptr;
    m_scroll_repeat_timer->stop();
}

// Commands

void VimMode::run_command(Web::Page& page, PageState& state, Binding const& binding, u32 count, Web::UIEvents::KeyCode key)
{
    using Scroll = Web::EventHandler::NavigationScroll;
    using WebView::VimEngineCommand;

    auto const* engine_command = WebView::find_vim_engine_command(binding.command);
    if (!engine_command || engine_command->command == VimEngineCommand::ReloadVimrc) {
        send_command(page, binding.command, binding.argument, count);
        return;
    }

    // NB: A step scrolls by the config's scroll step, times the count. The others scroll as far as they say.
    auto scroll = [&](Scroll scroll, bool is_by_step = false) {
        Optional<int> distance;
        if (is_by_step)
            distance = m_config.scroll_step * static_cast<int>(min(count, 100u));
        auto navigable = navigable_for_keys(page);
        if (!navigable)
            return;
        auto& event_handler = navigable->event_handler();
        auto area_before = event_handler.navigation_scroll_area();
        event_handler.perform_navigation_scroll(scroll, key, distance);
        // NB: The keys found an area to scroll on their own, which is shown, as it may not be the one meant.
        if (auto area = event_handler.navigation_scroll_area(); area && area != area_before) {
            auto areas = event_handler.navigation_scroll_areas();
            auto index = areas.find_first_index_if([&](auto const& candidate) { return candidate.ptr() == area.ptr(); });
            flash_scroll_area(page, *area, index.value_or(0), areas.size());
        }
    };

    switch (engine_command->command) {
    case VimEngineCommand::ScrollDown:
        return scroll(Scroll::Down, true);
    case VimEngineCommand::ScrollUp:
        return scroll(Scroll::Up, true);
    case VimEngineCommand::ScrollLeft:
        return scroll(Scroll::Left, true);
    case VimEngineCommand::ScrollRight:
        return scroll(Scroll::Right, true);
    case VimEngineCommand::ScrollPageDown:
        return scroll(Scroll::HalfPageDown);
    case VimEngineCommand::ScrollPageUp:
        return scroll(Scroll::HalfPageUp);
    case VimEngineCommand::ScrollFullPageDown:
        return scroll(Scroll::PageDown);
    case VimEngineCommand::ScrollFullPageUp:
        return scroll(Scroll::PageUp);
    case VimEngineCommand::ScrollToTop:
        return scroll(Scroll::Top);
    case VimEngineCommand::ScrollToBottom:
        return scroll(Scroll::Bottom);
    case VimEngineCommand::ScrollToLeft:
        return scroll(Scroll::LeftEdge);
    case VimEngineCommand::ScrollToRight:
        return scroll(Scroll::RightEdge);
    case VimEngineCommand::EnterInsertMode:
        state.mode = Mode::Insert;
        return;
    case VimEngineCommand::PassNextKey:
        state.mode = Mode::PassNextKey;
        return;
    case VimEngineCommand::FocusInput:
        if (count > 1)
            focus_input(page, count);
        else
            enter_hint_mode(page, state, HintAction::FocusInput);
        return;
    case VimEngineCommand::NextScrollArea:
        return choose_next_scroll_area(page, count);
    case VimEngineCommand::NextFrame:
        return focus_frame(page, false, count);
    case VimEngineCommand::MainFrame:
        return focus_frame(page, true, 1);
    case VimEngineCommand::GoNext:
        return follow_page_link(page, true);
    case VimEngineCommand::GoPrevious:
        return follow_page_link(page, false);
    case VimEngineCommand::LinkHints:
        return enter_hint_mode(page, state, HintAction::Click);
    case VimEngineCommand::LinkHintsToOpenInNewTab:
        return enter_hint_mode(page, state, HintAction::OpenInBackgroundTab);
    case VimEngineCommand::LinkHintsToOpenInNewForegroundTab:
        return enter_hint_mode(page, state, HintAction::OpenInForegroundTab);
    case VimEngineCommand::LinkHintsToCopyLinkUrl:
        return enter_hint_mode(page, state, HintAction::CopyLinkUrl);
    case VimEngineCommand::ReloadVimrc:
        break;
    }
    VERIFY_NOT_REACHED();
}

void VimMode::send_command(Web::Page& page, StringView command, String argument, u32 count)
{
    m_connection.async_did_request_vim_command(page.client().id(), MUST(String::from_utf8(command)), move(argument), count);
}

// Elements

static bool is_text_input(Web::DOM::Element const& element)
{
    // NB: Content behind a modal dialog is inert, and takes no focus.
    if (element.is_inert())
        return false;
    if (auto const* input = as_if<Web::HTML::HTMLInputElement>(element))
        return input_takes_text(*input) && !input->is_actually_disabled();
    if (auto const* text_area = as_if<Web::HTML::HTMLTextAreaElement>(element))
        return !text_area->is_actually_disabled();
    return element.is_editing_host();
}

static Web::CSSPixelRect visible_viewport(Web::HTML::LocalNavigable const& navigable)
{
    return { {}, navigable.viewport_size() };
}

// A point inside the element that a click there would reach the element at, if any: the element is not covered there.
static Optional<Web::CSSPixelPoint> reachable_point(Web::DOM::Document& document, Web::DOM::Element const& element, Web::CSSPixelRect const& visible_rect)
{
    auto inset_x = Web::CSSPixels::nearest_value_for(min(visible_rect.width().to_double() / 2, 6.0));
    auto inset_y = Web::CSSPixels::nearest_value_for(min(visible_rect.height().to_double() / 2, 6.0));
    Web::CSSPixelPoint points[] = {
        visible_rect.center(),
        { visible_rect.x() + inset_x, visible_rect.center().y() },
        { visible_rect.x() + inset_x, visible_rect.y() + inset_y },
    };
    for (auto point : points) {
        auto const* hit_node = Web::DOM::RustFFI::rust_dom_element_from_point(&document, point.x().to_double(), point.y().to_double());
        auto const* hit = as_if<Web::DOM::Element>(hit_node);
        if (!hit)
            continue;
        if (hit == &element || element.is_shadow_including_inclusive_ancestor_of(*hit))
            return point;
        // NB: A hit in a shadow tree is reported as the tree's host.
        if (hit->is_shadow_host() && hit->is_shadow_including_inclusive_ancestor_of(element))
            return point;
    }
    return {};
}

enum class Hintable : u8 {
    No,
    Yes,
    // Only a listener makes it clickable, as for the container a framework listens on for the whole page.
    ByListenerOnly,
};

static Hintable hintable(Web::DOM::Element const& element)
{
    using namespace Web::HTML;
    // NB: Content behind a modal dialog is inert, and a click there reaches nothing.
    if (element.is_inert())
        return Hintable::No;
    if (is<HTMLBodyElement>(element) || is<HTMLHtmlElement>(element))
        return Hintable::No;
    if (is<HTMLAnchorElement>(element))
        return element.has_attribute(AttributeNames::href) ? Hintable::Yes : Hintable::No;
    if (auto const* input = as_if<HTMLInputElement>(element))
        return input->is_actually_disabled() ? Hintable::No : Hintable::Yes;
    if (is<HTMLButtonElement>(element) || is<HTMLSelectElement>(element) || is<HTMLTextAreaElement>(element))
        return element.is_actually_disabled() ? Hintable::No : Hintable::Yes;
    if (element.local_name() == "summary"sv || element.is_editing_host())
        return Hintable::Yes;
    if (element.has_attribute(AttributeNames::onclick))
        return Hintable::Yes;

    if (auto role = element.get_attribute("role"_utf16_fly_string); role.has_value()) {
        static constexpr Array clickable_roles { "button"sv, "link"sv, "checkbox"sv, "radio"sv, "tab"sv, "menuitem"sv,
            "menuitemcheckbox"sv, "menuitemradio"sv, "option"sv, "switch"sv, "treeitem"sv, "combobox"sv, "textbox"sv };
        auto role_name = role->to_utf8();
        for (auto clickable_role : clickable_roles) {
            if (role_name.equals_ignoring_ascii_case(clickable_role))
                return Hintable::Yes;
        }
    }

    if (auto tab_index = element.get_attribute(AttributeNames::tabindex); tab_index.has_value()) {
        if (auto value = tab_index->to_utf8().to_number<int>(); value.has_value() && *value >= 0)
            return Hintable::Yes;
    }

    namespace UIEventNames = Web::UIEvents::EventNames;
    if (element.has_event_listener(UIEventNames::click) || element.has_event_listener(UIEventNames::mousedown) || element.has_event_listener(UIEventNames::pointerdown))
        return Hintable::ByListenerOnly;
    return Hintable::No;
}

void VimMode::focus_input(Web::Page& page, u32 count)
{
    if (!page.has_local_traversable())
        return;
    auto navigable = navigable_for_keys(page);
    auto document = navigable ? navigable->active_document() : nullptr;
    if (!document)
        return;

    auto viewport = visible_viewport(*navigable);
    Vector<GC::Ref<Web::DOM::Element>> inputs;
    document->for_each_shadow_including_inclusive_descendant([&](Web::DOM::Node& node) {
        // NB: The parts of the browser's own controls, such as the fields of a date input, are not the page's.
        if (node.is_shadow_root() && static_cast<Web::DOM::ShadowRoot&>(node).is_user_agent_internal())
            return Web::TraversalDecision::SkipChildrenAndContinue;
        auto* element = as_if<Web::DOM::Element>(node);
        if (!element || !is_text_input(*element))
            return Web::TraversalDecision::Continue;
        auto rect = bounding_client_rect(*element);
        if (!rect.is_empty() && rect.intersects(viewport))
            inputs.append(*element);
        return Web::TraversalDecision::Continue;
    });
    if (inputs.is_empty())
        return;

    auto index = min<size_t>(count, inputs.size()) - 1;
    focus_for_user(page, inputs[index]);
}

// Scroll areas

// A few words for an element: its tag, with its ID or else its first class.
static String describe_element(Web::DOM::Element const& element)
{
    StringBuilder builder;
    builder.append(MUST(element.lowercased_local_name().view().to_utf8()));
    if (auto id = element.get_attribute(Web::HTML::AttributeNames::id); id.has_value() && !id->is_empty()) {
        builder.appendff("#{}", id->to_utf8());
    } else if (auto class_name = element.get_attribute(Web::HTML::AttributeNames::class_); class_name.has_value()) {
        auto classes = class_name->to_utf8();
        auto first_class = classes.bytes_as_string_view().trim_whitespace().split_view(' ');
        if (!first_class.is_empty())
            builder.appendff(".{}", first_class.first());
    }
    return builder.to_string_without_validation();
}

void VimMode::flash(Web::DOM::Document& document, Web::CSSPixelRect rect, AK::Duration duration)
{
    if (auto previous = m_flash_document.ptr(); previous && previous.ptr() != &document) {
        if (auto overlay = previous->vim_hint_overlay(); overlay.has_value()) {
            overlay->highlight = {};
            previous->set_vim_hint_overlay(overlay->hints.is_empty() ? Optional<Web::Painting::VimHintOverlay> {} : overlay);
        }
    }
    auto overlay = document.vim_hint_overlay().value_or({});
    overlay.highlight = rect;
    document.set_vim_hint_overlay(move(overlay));
    m_flash_document = document;
    m_flash_timer->set_interval(duration);
    m_flash_timer->restart();
}

void VimMode::flash_scroll_area(Web::Page& page, Web::DOM::Element& area, size_t index, size_t count)
{
    auto& document = area.document();
    auto navigable = document.navigable();
    if (!navigable)
        return;
    auto viewport = visible_viewport(*navigable);
    auto is_viewport = &area == document.document_element();
    flash(document, is_viewport ? viewport : bounding_client_rect(area).intersected(viewport));
    auto name = is_viewport ? "the page"_string : describe_element(area);
    send_command(page, "echo"sv, MUST(String::formatted("Scrolling {}   {}/{}", name, index + 1, count)), 1);
}

// The areas the keys can scroll go round, from the one they scroll now. A count chooses one by its place.
void VimMode::choose_next_scroll_area(Web::Page& page, u32 count)
{
    auto navigable = navigable_for_keys(page);
    if (!navigable || !navigable->active_document())
        return;
    auto& event_handler = navigable->event_handler();
    auto areas = event_handler.navigation_scroll_areas();
    if (areas.is_empty()) {
        send_command(page, "echo"sv, "Nothing here scrolls"_string, 1);
        return;
    }

    Optional<size_t> current;
    if (auto area = event_handler.navigation_scroll_area())
        current = areas.find_first_index_if([&](auto const& candidate) { return candidate.ptr() == area.ptr(); });
    size_t index = 0;
    if (count > 1)
        index = min<size_t>(count, areas.size()) - 1;
    else if (current.has_value())
        index = (*current + 1) % areas.size();

    event_handler.set_navigation_scroll_area(areas[index]);
    flash_scroll_area(page, areas[index], index, areas.size());
}

// Frames

// NB: A frame smaller than this is no place to read, such as an ad's tracking frame.
static constexpr int minimum_frame_width = 48;
static constexpr int minimum_frame_height = 32;

// The frames of the page in sight go round, from the one the keys are in. Only the process that hosts the page's own
// frame sees them all, so a frame hosted elsewhere asks it, through the browser.
void VimMode::focus_frame(Web::Page& page, bool main_frame, u32 count)
{
    if (!page.has_local_traversable()) {
        send_command(page, main_frame ? "mainFrame"sv : "nextFrame"sv, {}, count);
        return;
    }
    auto top = page.local_traversable();
    auto document = top->active_document();
    if (!document)
        return;
    auto viewport = visible_viewport(*top);

    struct Frame {
        GC::Ref<Web::HTML::Navigable> navigable;
        GC::Ptr<Web::DOM::Element> container;
        Web::CSSPixelRect rect;
    };
    Vector<Frame> frames;
    frames.append({ *top, nullptr, viewport });
    document->for_each_shadow_including_inclusive_descendant([&](Web::DOM::Node& node) {
        if (node.is_shadow_root() && static_cast<Web::DOM::ShadowRoot&>(node).is_user_agent_internal())
            return Web::TraversalDecision::SkipChildrenAndContinue;
        auto* container = as_if<Web::HTML::NavigableContainer>(node);
        if (!container || !container->content_navigable())
            return Web::TraversalDecision::Continue;
        auto rect = bounding_client_rect(*container).intersected(viewport);
        if (rect.width().to_double() < minimum_frame_width || rect.height().to_double() < minimum_frame_height)
            return Web::TraversalDecision::Continue;
        frames.append({ *container->content_navigable(), container, rect });
        return Web::TraversalDecision::Continue;
    });

    size_t current = 0;
    auto focused = page.focused_navigable();
    for (size_t i = 0; i < frames.size(); ++i) {
        if (frames[i].navigable.ptr() == focused.ptr())
            current = i;
    }
    if (!main_frame && frames.size() == 1) {
        send_command(page, "echo"sv, "No frames here"_string, 1);
        return;
    }
    auto index = main_frame ? 0 : (current + count) % frames.size();
    auto const& frame = frames[index];

    // NB: The page focuses the frame for itself, and the browser tells the other pages of the tab, among them the one
    //     that hosts the frame if it is hosted elsewhere.
    page.set_focused_navigable(*frame.navigable);
    m_connection.async_did_request_vim_frame_focus(page.client().id(), frame.navigable->id());

    flash(*document, frame.rect);
    auto name = frame.container ? describe_element(*frame.container) : "the page"_string;
    send_command(page, "echo"sv, MUST(String::formatted("Keys in {}   {}/{}", name, index + 1, frames.size())), 1);
}

// Next and previous pages

// NB: Words come first, as a link that says "Next" is surer than one that only shows an arrow.
static constexpr StringView next_page_patterns[] = { "next"sv, "next page"sv, "older"sv, "more"sv, "›"sv, "»"sv, "→"sv, ">"sv, ">>"sv };
static constexpr StringView previous_page_patterns[] = { "prev"sv, "previous"sv, "previous page"sv, "newer"sv, "‹"sv, "«"sv, "←"sv, "<"sv, "<<"sv };

// Whether the text of a link says the pattern: all of it, or a word at its start or end, as in "Next page ›".
static bool link_text_matches(StringView text, StringView pattern)
{
    if (text.equals_ignoring_ascii_case(pattern))
        return true;
    auto is_word = is_ascii_alpha(pattern[0]);
    auto is_boundary = [&](StringView rest) { return rest.is_empty() || !is_word || !is_ascii_alphanumeric(rest[0]); };
    if (text.starts_with(pattern, CaseSensitivity::CaseInsensitive) && is_boundary(text.substring_view(pattern.length())))
        return true;
    if (text.ends_with(pattern, CaseSensitivity::CaseInsensitive)) {
        auto before = text.substring_view(0, text.length() - pattern.length());
        return before.is_empty() || !is_word || !is_ascii_alphanumeric(before[before.length() - 1]);
    }
    return false;
}

// The page's own link to its next or previous page, rel=next or rel=prev, or else a link that says so, as pages of
// search results, forums and articles have.
void VimMode::follow_page_link(Web::Page& page, bool forward)
{
    auto navigable = navigable_for_keys(page);
    auto document = navigable ? navigable->active_document() : nullptr;
    if (!document)
        return;
    auto rel = forward ? "next"sv : "prev"sv;

    auto has_rel = [&](Web::DOM::Element const& element) {
        auto value = element.get_attribute(Web::HTML::AttributeNames::rel);
        if (!value.has_value())
            return false;
        auto rels = value->to_utf8();
        for (auto token : rels.bytes_as_string_view().split_view_if([](char c) { return is_ascii_space(c); })) {
            if (token.equals_ignoring_ascii_case(rel) || (!forward && token.equals_ignoring_ascii_case("previous"sv)))
                return true;
        }
        return false;
    };

    GC::Ptr<Web::DOM::Element> link_with_rel;
    GC::Ptr<Web::HTML::HTMLElement> anchor_with_rel;
    Vector<GC::Ref<Web::HTML::HTMLElement>> links;
    document->for_each_shadow_including_inclusive_descendant([&](Web::DOM::Node& node) {
        if (node.is_shadow_root() && static_cast<Web::DOM::ShadowRoot&>(node).is_user_agent_internal())
            return Web::TraversalDecision::SkipChildrenAndContinue;
        auto* element = as_if<Web::HTML::HTMLElement>(node);
        if (!element || element->is_inert())
            return Web::TraversalDecision::Continue;
        auto is_anchor = is<Web::HTML::HTMLAnchorElement>(*element) && element->has_attribute(Web::HTML::AttributeNames::href);
        auto is_button = is<Web::HTML::HTMLButtonElement>(*element) && !element->is_actually_disabled();
        if (element->local_name() == "link"sv && has_rel(*element) && !link_with_rel)
            link_with_rel = element;
        else if (is_anchor && has_rel(*element) && !anchor_with_rel)
            anchor_with_rel = element;
        else if (is_anchor || is_button)
            links.append(*element);
        return Web::TraversalDecision::Continue;
    });

    auto announce = [&](StringView what) {
        send_command(page, "echo"sv, MUST(String::formatted("{} page: {}", forward ? "Next"sv : "Previous"sv, what)), 1);
    };

    if (anchor_with_rel) {
        announce("the page's own link"sv);
        anchor_with_rel->click();
        return;
    }
    if (link_with_rel) {
        if (auto href = link_with_rel->get_attribute(Web::HTML::AttributeNames::href); href.has_value()) {
            if (auto url = URL::Parser::basic_parse(href->to_utf8(), document->base_url()); url.has_value()) {
                announce("the page's own link"sv);
                send_command(page, "open"sv, url->serialize(), 1);
                return;
            }
        }
    }

    // NB: A link must show to be the one meant: pages hide copies of their links for small screens and such.
    for (auto pattern : forward ? ReadonlySpan<StringView> { next_page_patterns } : ReadonlySpan<StringView> { previous_page_patterns }) {
        for (auto const& link : links) {
            auto rect = bounding_client_rect(*link);
            if (rect.is_empty())
                continue;
            auto label = link->get_attribute("aria-label"_utf16_fly_string);
            auto text = label.has_value() ? label->to_utf8() : link->descendant_text_content().to_utf8();
            auto trimmed = text.bytes_as_string_view().trim_whitespace();
            if (trimmed.is_empty() || trimmed.length() > 40 || !link_text_matches(trimmed, pattern))
                continue;
            announce(trimmed);
            link->click();
            return;
        }
    }
    send_command(page, "echo"sv, MUST(String::formatted("No {} page found", forward ? "next"sv : "previous"sv)), 1);
}

// Link hints

void VimMode::enter_hint_mode(Web::Page& page, PageState& state, HintAction action)
{
    // NB: Hints are placed in the viewport of the tab, so only the process that hosts its top-level document has them.
    if (!page.has_local_traversable())
        return;
    auto navigable = page.local_traversable();
    auto document = navigable->active_document();
    if (!document)
        return;

    auto viewport = visible_viewport(*navigable);
    auto viewport_area = viewport.width().to_double() * viewport.height().to_double();

    struct Candidate {
        GC::Ref<Web::DOM::Element> element;
        Web::CSSPixelPoint click_point;
        Web::CSSPixelRect rect;
    };
    Vector<Candidate> candidates;
    HashMap<Web::DOM::Element const*, size_t> candidate_indices;

    document->for_each_shadow_including_inclusive_descendant([&](Web::DOM::Node& node) {
        // NB: The parts of the browser's own controls, such as the fields of a date input, are not the page's.
        if (node.is_shadow_root() && static_cast<Web::DOM::ShadowRoot&>(node).is_user_agent_internal())
            return Web::TraversalDecision::SkipChildrenAndContinue;
        auto* element = as_if<Web::DOM::Element>(node);
        if (!element)
            return Web::TraversalDecision::Continue;
        auto kind = action == HintAction::FocusInput ? (is_text_input(*element) ? Hintable::Yes : Hintable::No) : hintable(*element);
        if (kind == Hintable::No)
            return Web::TraversalDecision::Continue;
        if (action == HintAction::CopyLinkUrl && !is<Web::HTML::HTMLAnchorElement>(*element))
            return Web::TraversalDecision::Continue;

        auto rect = bounding_client_rect(*element);
        auto visible_rect = rect.intersected(viewport);
        if (visible_rect.is_empty())
            return Web::TraversalDecision::Continue;
        if (kind == Hintable::ByListenerOnly && visible_rect.width().to_double() * visible_rect.height().to_double() > viewport_area / 2)
            return Web::TraversalDecision::Continue;

        auto point = reachable_point(*document, *element, visible_rect);
        if (!point.has_value())
            return Web::TraversalDecision::Continue;
        candidate_indices.set(element, candidates.size());
        candidates.append({ *element, *point, rect });
        return Web::TraversalDecision::Continue;
    });

    // An element inside another that has much the same box, as the text of a link, is the same target: the outer one
    // keeps the hint.
    auto is_same_box = [](Web::CSSPixelRect const& a, Web::CSSPixelRect const& b) {
        auto close = [](Web::CSSPixels x, Web::CSSPixels y) {
            auto difference = (x - y).to_double();
            return difference >= -4 && difference <= 4;
        };
        return close(a.x(), b.x()) && close(a.y(), b.y()) && close(a.width(), b.width()) && close(a.height(), b.height());
    };
    Vector<Candidate> targets;
    for (auto const& candidate : candidates) {
        bool is_inside_same_target = false;
        for (auto ancestor = candidate.element->parent_element(); ancestor; ancestor = ancestor->parent_element()) {
            if (auto index = candidate_indices.get(ancestor.ptr()); index.has_value() && is_same_box(candidates[*index].rect, candidate.rect)) {
                is_inside_same_target = true;
                break;
            }
        }
        if (!is_inside_same_target)
            targets.append(candidate);
    }

    if (targets.is_empty())
        return;

    // NB: With one field to choose from, there is nothing to choose.
    if (action == HintAction::FocusInput && targets.size() == 1) {
        focus_for_user(page, targets[0].element);
        return;
    }

    auto labels = WebView::vim_hint_labels(m_config.hint_characters, targets.size());
    state.hints.clear();
    for (size_t i = 0; i < targets.size(); ++i)
        state.hints.append({ .label = labels[i], .element = targets[i].element, .click_point = targets[i].click_point, .rect = targets[i].rect });
    state.typed_hint = {};
    state.hint_action = action;
    state.hint_document = *document;
    state.mode = Mode::Hints;
    show_hints(state);
}

void VimMode::exit_hint_mode(PageState& state)
{
    state.mode = Mode::Normal;
    state.hints.clear();
    state.typed_hint = {};
    if (auto document = state.hint_document.ptr())
        document->set_vim_hint_overlay({});
    state.hint_document = nullptr;
}

// The hints whose labels start with the letters typed so far are painted over the page, with those letters dimmed.
void VimMode::show_hints(PageState& state)
{
    auto document = state.hint_document.ptr();
    if (!document)
        return;
    Web::Painting::VimHintOverlay overlay { .hints = {}, .typed_length = state.typed_hint.bytes().size(), .highlight = {} };
    for (auto const& hint : state.hints) {
        if (hint.label.starts_with_bytes(state.typed_hint))
            overlay.hints.append({ .rect = hint.rect, .label = hint.label.to_ascii_uppercase() });
    }
    document->set_vim_hint_overlay(move(overlay));
}

Optional<Web::EventResult> VimMode::handle_key_in_hint_mode(Web::Page& page, PageState& state, Optional<u32> character, bool is_backspace)
{
    if (is_backspace) {
        auto typed = state.typed_hint.bytes_as_string_view();
        if (typed.is_empty()) {
            exit_hint_mode(state);
        } else {
            state.typed_hint = MUST(String::from_utf8(typed.substring_view(0, typed.length() - 1)));
            show_hints(state);
        }
        return Web::EventResult::Handled;
    }

    auto typed_character = character.has_value() && is_ascii(*character) ? static_cast<char>(to_ascii_lowercase(*character)) : '\0';
    if (typed_character == '\0' || !m_config.hint_characters.bytes_as_string_view().contains(typed_character)) {
        // NB: Escape, or any other key, ends the hints.
        exit_hint_mode(state);
        return Web::EventResult::Handled;
    }

    state.typed_hint = MUST(String::formatted("{}{}", state.typed_hint, typed_character));

    Optional<Hint> match;
    size_t matching_count = 0;
    for (auto const& hint : state.hints) {
        if (!hint.label.starts_with_bytes(state.typed_hint))
            continue;
        ++matching_count;
        if (hint.label == state.typed_hint)
            match = hint;
    }

    if (matching_count == 0) {
        exit_hint_mode(state);
        return Web::EventResult::Handled;
    }
    if (match.has_value()) {
        auto action_hint = match.release_value();
        exit_hint_mode(state);
        activate_hint(page, state, action_hint);
        return Web::EventResult::Handled;
    }

    show_hints(state);
    return Web::EventResult::Handled;
}

void VimMode::activate_hint(Web::Page& page, PageState& state, Hint const& hint)
{
    auto element = hint.element.ptr();
    if (!element || !element->is_connected())
        return;

    // NB: The hint's element is outlined for a moment, so the user sees what was chosen, however slow the page is to
    //     answer the click.
    flash(element->document(), hint.rect, AK::Duration::from_milliseconds(300));

    Optional<String> link_url;
    // NB: The link's URL is resolved here, as its href getter isn't exported to this process's code.
    if (is<Web::HTML::HTMLAnchorElement>(*element)) {
        if (auto href = element->get_attribute(Web::HTML::AttributeNames::href); href.has_value()) {
            if (auto url = URL::Parser::basic_parse(href->to_utf8(), element->document().base_url()); url.has_value())
                link_url = url->serialize();
        }
    }

    // NB: A link opens in a new tab as a Ctrl+click on it does (Ctrl+Shift+click for the foreground), never from a URL
    //     sent to the UI: the UI then checks the navigation as it checks any link the page asks to open, and opens one
    //     tab for the key press the view delivered.
    unsigned modifiers = 0;
    switch (state.hint_action) {
    case HintAction::CopyLinkUrl:
        if (link_url.has_value())
            send_command(page, "copyText"sv, link_url.release_value(), 1);
        return;
    case HintAction::OpenInBackgroundTab:
        if (link_url.has_value())
            modifiers = Web::UIEvents::Mod_PlatformCtrl;
        break;
    case HintAction::OpenInForegroundTab:
        if (link_url.has_value())
            modifiers = Web::UIEvents::Mod_PlatformCtrl | Web::UIEvents::Mod_Shift;
        break;
    case HintAction::FocusInput:
        focus_for_user(page, *element);
        return;
    case HintAction::Click:
        break;
    }

    // NB: The click is the user's own, through the same path as the mouse: it focuses, activates, and follows links as
    //     a click with the mouse does.
    auto point = page.css_to_device_point(hint.click_point);
    page.handle_mousedown(point, point, Web::UIEvents::MouseButton::Primary, Web::UIEvents::MouseButton::Primary, modifiers, 1);
    page.handle_mouseup(point, point, Web::UIEvents::MouseButton::Primary, 0, modifiers);

    // NB: The click leaves the link hovered, which shows its URL until the real pointer moves. The pointer never was
    //     there, so it leaves again.
    if (link_url.has_value())
        page.handle_mouseleave();
}

}
