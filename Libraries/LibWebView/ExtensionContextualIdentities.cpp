/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <LibWebView/Application.h>
#include <LibWebView/Extension.h>
#include <LibWebView/ExtensionContextualIdentities.h>
#include <LibWebView/ExtensionRegistry.h>
#include <LibWebView/WebContentPage.h>

namespace WebView::ExtensionContextualIdentities {

// The container as contextual_identities.rs reads it, see Container::from_json().
static JsonObject container_json(Container const& container)
{
    JsonObject object;
    object.set("id"sv, container.id.value);
    object.set("name"sv, container.name.view());
    object.set("color"sv, container.color.view());
    object.set("icon"sv, container.icon.view());
    return object;
}

static String identity_json(Container const& container)
{
    return Extension::contextual_identity_json(container_json(container).serialized());
}

void handle_request(WebContentPage& page, Extension const& extension, Web::HTML::CrossProcessId document_id, u64 request_id, StringView function_name, StringView arguments_json)
{
    auto& registry = Application::container_registry();
    JsonArray containers;
    for (auto const& container : registry.containers())
        containers.must_append(container_json(container));

    auto resolve = [&](Optional<String> json) { page.async_deliver_extension_api_response(document_id, {}, request_id, {}, move(json)); };
    auto reject = [&](String message) { page.async_deliver_extension_api_response(document_id, {}, request_id, move(message), {}); };
    auto reject_with = [&](Error const& error) { reject(MUST(String::formatted("{}", error))); };

    auto answer = extension.handle_contextual_identities_request(function_name, arguments_json, containers.serialized());
    switch (answer.kind) {
    case ExtensionContextualIdentitiesAnswer::Kind::Result:
        resolve(move(answer.value));
        break;
    case ExtensionContextualIdentitiesAnswer::Kind::Error:
        reject(move(answer.value));
        break;
    case ExtensionContextualIdentitiesAnswer::Kind::Create: {
        auto container = Application::the().create_container(move(answer.container.name), move(answer.container.color), move(answer.container.icon));
        if (container.is_error())
            reject_with(container.error());
        else
            resolve(identity_json(container.value()));
        break;
    }
    case ExtensionContextualIdentitiesAnswer::Kind::Update:
        if (auto result = registry.update_container(answer.container.id, answer.container.name, answer.container.color, answer.container.icon); result.is_error())
            reject_with(result.error());
        else
            resolve(identity_json(answer.container));
        break;
    case ExtensionContextualIdentitiesAnswer::Kind::Remove:
        // NB: As in other browsers, the tabs of the container close without asking, also one with a page of the extension.
        Application::the().close_and_remove_container(answer.container.id, [page = NonnullRefPtr { page }, document_id, request_id, json = identity_json(answer.container)](ErrorOr<void> result) {
            if (!page->is_open())
                return;
            if (result.is_error())
                page->async_deliver_extension_api_response(document_id, {}, request_id, MUST(String::formatted("{}", result.error())), {});
            else
                page->async_deliver_extension_api_response(document_id, {}, request_id, {}, json);
        });
        break;
    case ExtensionContextualIdentitiesAnswer::Kind::Move:
        if (auto result = registry.move_containers(answer.moved, answer.position); result.is_error())
            reject_with(result.error());
        else
            resolve({});
        break;
    }
}

void container_did_change(ContainerChange change, Container const& container)
{
    String event_name;
    switch (change) {
    case ContainerChange::Created:
        event_name = "contextualIdentities.onCreated"_string;
        break;
    case ContainerChange::Updated:
        event_name = "contextualIdentities.onUpdated"_string;
        break;
    case ContainerChange::Removed:
        event_name = "contextualIdentities.onRemoved"_string;
        break;
    case ContainerChange::SitesChanged:
    case ContainerChange::Moved:
        return;
    }
    auto arguments = MUST(String::formatted("[{{\"contextualIdentity\":{}}}]", identity_json(container)));
    for (auto const& extension : Application::extension_registry().extensions()) {
        if (!extension->is_loaded() || !extension->has_contextual_identities())
            continue;
        WebContentPage::for_each_extension_document(*extension, [&](WebContentPage& page, Web::HTML::CrossProcessId document_id) { page.async_deliver_extension_event(document_id, {}, 0, event_name, arguments); }, WebContentPage::IncludeDocumentsToCommit::Yes);
    }
}

}
