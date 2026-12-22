/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <LibHTTP/Cookie/ParsedCookie.h>
#include <LibURL/Parser.h>
#include <LibWebView/Application.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/CookieJar.h>
#include <LibWebView/Extension.h>
#include <LibWebView/ExtensionCookies.h>
#include <LibWebView/ExtensionRegistry.h>
#include <LibWebView/ExtensionTabs.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>

namespace WebView::ExtensionCookies {

static StringView same_site_name(HTTP::Cookie::SameSite same_site)
{
    switch (same_site) {
    case HTTP::Cookie::SameSite::None:
        return "no_restriction"sv;
    case HTTP::Cookie::SameSite::Lax:
        return "lax"sv;
    case HTTP::Cookie::SameSite::Strict:
        return "strict"sv;
    case HTTP::Cookie::SameSite::Default:
        break;
    }
    return "unspecified"sv;
}

// The cookie of the jar of a session that is as private as given, and of the container, if any, as cookies.rs reads it,
// see JarCookie::from_json().
static JsonObject cookie_json(HTTP::Cookie::Cookie const& cookie, IsPrivate is_private, Optional<ContainerId> container_id)
{
    JsonObject object;
    object.set("private"sv, is_private == IsPrivate::Yes);
    object.set("container"sv, container_id.has_value() ? container_id->value : 0u);
    object.set("name"sv, cookie.name);
    object.set("value"sv, cookie.value);
    object.set("domain"sv, cookie.domain);
    object.set("hostOnly"sv, cookie.host_only);
    object.set("path"sv, cookie.path);
    object.set("secure"sv, cookie.secure);
    object.set("httpOnly"sv, cookie.http_only);
    object.set("sameSite"sv, same_site_name(cookie.same_site));
    if (cookie.persistent)
        object.set("expiry"sv, cookie.expiry_time.milliseconds_since_epoch());
    object.set("creation"sv, cookie.creation_time.milliseconds_since_epoch());
    object.set("partitionKey"sv, cookie.partition_key.to_utf8());
    return object;
}

// The session of the container whose store the storeId of the details of the call names, if there is such a container. Any
// other storeId that names no store is for cookies.rs to refuse.
static RefPtr<BrowsingSession> container_session_of_call(StringView arguments_json)
{
    auto arguments = JsonValue::from_string(arguments_json);
    if (arguments.is_error() || !arguments.value().is_array() || arguments.value().as_array().is_empty() || !arguments.value().as_array().at(0).is_object())
        return {};
    auto store_id = arguments.value().as_array().at(0).as_object().get_string("storeId"sv);
    if (!store_id.has_value())
        return {};
    for (auto const& container : Application::container_registry().containers()) {
        if (*store_id != MUST(String::formatted("firefox-container-{}", container.id.value)))
            continue;
        auto session = Application::session_for_container(container.id);
        if (session.is_error()) {
            warnln("Unable to open container '{}' for an extension: {}", container.name, session.error());
            return {};
        }
        return session.release_value();
    }
    return {};
}

// The cookies of the jar that the call may find, as cookies.rs reads them, which picks from them: for details with a
// URL, those that the host of the URL may get; else for details with a domain, those of the domain and its subdomains;
// and of those, the ones with the name of the details, if they have one. set() and getAllCookieStores() find none.
static void append_candidate_cookies(JsonArray& cookies, BrowsingSession& session, StringView function_name, StringView arguments_json)
{
    if (!function_name.is_one_of("get"sv, "getAll"sv, "remove"sv))
        return;
    auto arguments = JsonValue::from_string(arguments_json);
    if (arguments.is_error() || !arguments.value().is_array() || arguments.value().as_array().is_empty() || !arguments.value().as_array().at(0).is_object())
        return;
    auto const& details = arguments.value().as_array().at(0).as_object();
    Optional<ByteString> host;
    Optional<ByteString> domain;
    if (auto url_string = details.get_string("url"sv); url_string.has_value()) {
        auto url = URL::Parser::basic_parse(*url_string);
        if (!url.has_value() || !url->host().has_value())
            return;
        host = url->serialized_host().to_byte_string().to_lowercase();
    } else if (auto domain_string = details.get_string("domain"sv); domain_string.has_value()) {
        auto lowercase = domain_string->to_byte_string().to_lowercase();
        domain = lowercase.starts_with('.') ? lowercase.substring(1) : lowercase;
    }
    auto name = details.get_string("name"sv);
    // NB: A domain and its subdomains, in either direction.
    auto is_same_or_subdomain = [](StringView subdomain, StringView domain) {
        return subdomain == domain || (subdomain.ends_with(domain) && subdomain.length() > domain.length() && subdomain[subdomain.length() - domain.length() - 1] == '.');
    };
    for (auto const& cookie : session.cookie_jar->get_all_cookies()) {
        if (name.has_value() && cookie.name != *name)
            continue;
        if (host.has_value() && !is_same_or_subdomain(*host, cookie.domain))
            continue;
        if (domain.has_value() && !is_same_or_subdomain(cookie.domain, *domain))
            continue;
        cookies.must_append(cookie_json(cookie, session.is_private(), session.container_id()));
    }
}

// Sets the cookie that cookies.rs describes, see CookieToSet::to_json(), as a Set-Cookie header of a response from its
// URL would, so that the jar refuses what such a header could not set.
static Optional<HTTP::Cookie::Cookie> set_cookie(CookieJar& jar, StringView json)
{
    auto parsed = JsonValue::from_string(json);
    if (parsed.is_error() || !parsed.value().is_object())
        return {};
    auto const& object = parsed.value().as_object();
    auto url = URL::Parser::basic_parse(object.get_string("url"sv).value_or({}));
    if (!url.has_value())
        return {};
    HTTP::Cookie::ParsedCookie cookie;
    cookie.name = object.get_string("name"sv).value_or({});
    cookie.value = object.get_string("value"sv).value_or({});
    if (auto domain = object.get_string("domain"sv); domain.has_value())
        cookie.domain = *domain;
    if (auto path = object.get_string("path"sv); path.has_value())
        cookie.path = *path;
    cookie.secure_attribute_present = object.get_bool("secure"sv).value_or(false);
    cookie.http_only_attribute_present = object.get_bool("httpOnly"sv).value_or(false);
    if (auto same_site = object.get_string("sameSite"sv); same_site.has_value())
        cookie.same_site_attribute = HTTP::Cookie::same_site_from_string(*same_site);
    if (auto expiry = object.get_double_with_precision_loss("expiry"sv); expiry.has_value())
        cookie.expiry_time_from_max_age_attribute = UnixDateTime::from_milliseconds_since_epoch(static_cast<i64>(*expiry));
    Optional<HTTP::Cookie::PartitionContext> partition_context;
    if (auto site = object.get_string("partitionSite"sv); site.has_value())
        partition_context = HTTP::Cookie::PartitionContext { .top_level_site = Utf16String::from_utf8(*site), .has_cross_site_ancestor = true };
    return jar.set_cookie_and_return_it(*url, cookie, HTTP::Cookie::Source::Http, partition_context, HTTP::Cookie::SameSiteContext::same_site());
}

// Removes the cookie that cookies.rs names, see JarCookie::from_json().
static void remove_cookie(CookieJar& jar, StringView json)
{
    auto parsed = JsonValue::from_string(json);
    if (parsed.is_error() || !parsed.value().is_object())
        return;
    auto const& object = parsed.value().as_object();
    (void)jar.delete_cookie({
        .name = object.get_string("name"sv).value_or({}),
        .domain = object.get_string("domain"sv).value_or({}),
        .host_only = object.get_bool("hostOnly"sv).value_or(false),
        .path = object.get_string("path"sv).value_or({}),
        .partition_key = Utf16String::from_utf8(object.get_string("partitionKey"sv).value_or({})),
    });
}

void handle_request(WebContentPage& page, Extension const& extension, Web::HTML::CrossProcessId document_id, u64 request_id, StringView function_name, StringView arguments_json)
{
    auto respond = [&](ExtensionAPIAnswer answer) {
        if (answer.kind == ExtensionAPIAnswer::Kind::Result)
            page.async_deliver_extension_api_response(document_id, {}, request_id, {}, move(answer.value));
        else
            page.async_deliver_extension_api_response(document_id, {}, request_id, move(answer.value), {});
    };
    // NB: The private store is open to an extension that runs in private windows, while there is a private session.
    auto private_session = extension.may_run_in(IsPrivate::Yes) ? Application::private_session_if_open() : nullptr;
    // NB: Without a view, only this holds the session of a container, so it must outlive the use of its jar.
    auto container_session = container_session_of_call(arguments_json);
    auto session_of = [&](StringView cookie_json) -> BrowsingSession* {
        auto parsed = JsonValue::from_string(cookie_json);
        if (parsed.is_error() || !parsed.value().is_object())
            return nullptr;
        auto const& cookie = parsed.value().as_object();
        if (cookie.get_bool("private"sv).value_or(false))
            return private_session.ptr();
        auto container = cookie.get_u32("container"sv).value_or(0);
        if (container == 0)
            return &Application::default_session();
        if (container_session && container_session->container_id()->value == container)
            return container_session.ptr();
        return nullptr;
    };
    JsonArray candidates;
    append_candidate_cookies(candidates, Application::default_session(), function_name, arguments_json);
    if (container_session)
        append_candidate_cookies(candidates, *container_session, function_name, arguments_json);
    Optional<Vector<u64>> private_tab_ids;
    if (private_session) {
        append_candidate_cookies(candidates, *private_session, function_name, arguments_json);
        private_tab_ids = ExtensionTabs::tab_ids(IsPrivate::Yes);
    }
    Optional<ReadonlySpan<u64>> private_tab_span;
    if (private_tab_ids.has_value())
        private_tab_span = private_tab_ids->span();
    auto answer = extension.handle_cookies_request(function_name, arguments_json, candidates.serialized(), ExtensionTabs::placed_tabs(), private_tab_span, page.client().is_private());
    switch (answer.kind) {
    case ExtensionCookiesAnswer::Kind::Result:
        respond({ ExtensionAPIAnswer::Kind::Result, move(answer.value) });
        break;
    case ExtensionCookiesAnswer::Kind::Error:
        respond({ ExtensionAPIAnswer::Kind::Error, move(answer.value) });
        break;
    case ExtensionCookiesAnswer::Kind::Set: {
        auto* session = session_of(answer.cookie_json);
        if (!session) {
            respond({ ExtensionAPIAnswer::Kind::Error, "There is no such cookie store"_string });
            break;
        }
        auto stored = set_cookie(*session->cookie_jar, answer.cookie_json);
        respond(extension.cookies_set_result(answer.cookie_json, stored.has_value() ? cookie_json(*stored, session->is_private(), session->container_id()).serialized() : String {}));
        break;
    }
    case ExtensionCookiesAnswer::Kind::Remove:
        if (auto* session = session_of(answer.cookie_json))
            remove_cookie(*session->cookie_jar, answer.cookie_json);
        respond({ ExtensionAPIAnswer::Kind::Result, move(answer.value) });
        break;
    }
}

void cookie_did_change(HTTP::Cookie::Cookie const& cookie, CookieChange change, IsPrivate is_private, Optional<ContainerId> container_id)
{
    Optional<String> json;
    auto cause = [&] {
        switch (change.cause) {
        case CookieChange::Cause::Overwrite:
            return "overwrite"sv;
        case CookieChange::Cause::Expired:
            return "expired"sv;
        case CookieChange::Cause::ExpiredOverwrite:
            return "expired_overwrite"sv;
        case CookieChange::Cause::Explicit:
            break;
        }
        return "explicit"sv;
    }();
    for (auto const& extension : Application::extension_registry().extensions()) {
        if (!extension->is_loaded() || !extension->has_cookie_access())
            continue;
        if (!json.has_value())
            json = cookie_json(cookie, is_private, container_id).serialized();
        auto arguments = extension->cookie_changed_event(*json, change.removed, cause);
        if (!arguments.has_value())
            continue;
        auto event_name = "cookies.onChanged"_string;
        WebContentPage::for_each_extension_document(*extension, [&](WebContentPage& page, Web::HTML::CrossProcessId document_id) { page.async_deliver_extension_event(document_id, {}, 0, event_name, *arguments); }, WebContentPage::IncludeDocumentsToCommit::Yes);
    }
}

}
