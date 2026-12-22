/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <LibWebCommon/HTML/CrossProcessId.h>
#include <LibWebView/ContainerRegistry.h>
#include <LibWebView/Forward.h>

// The Hub's side of the contextualIdentities API of extensions, whose identities are the containers of the browser.
// What a call asks for is decided in LibWebView/Rust/src/web_extensions/contextual_identities.rs.
// https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities
namespace WebView::ExtensionContextualIdentities {

void handle_request(WebContentPage&, Extension const&, Web::HTML::CrossProcessId document_id, u64 request_id, StringView function_name, StringView arguments_json);

// Fires the event for the change in the pages of each extension with the permission, whatever made the change.
void container_did_change(ContainerChange, Container const&);

}
