/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibFetch/Fetch/Engine/FetchExecutor.h>
#include <LibWebView/Application.h>
#include <LibWebView/BlobURLStore.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/CookieJar.h>
#include <LibWebView/ExtensionDownloads.h>
#include <LibWebView/FetchController.h>
#include <LibWebView/FileSystemStore.h>
#include <LibWebView/HSTSStore.h>
#include <LibWebView/IndexedDBRegistry.h>
#include <LibWebView/IndexedDBStore.h>
#include <LibWebView/PermissionManager.h>
#include <LibWebView/ServiceWorkerCacheStore.h>
#include <LibWebView/ServiceWorkerRegistry.h>
#include <LibWebView/ServiceWorkerStore.h>
#include <LibWebView/StorageJar.h>

namespace WebView {

static u64 s_next_id { 1 };

BrowsingSession::BrowsingSession(SessionKind kind, Optional<ContainerId> container_id)
    : service_worker_registry(make<ServiceWorkerRegistry>(*this))
    , m_id(s_next_id++)
    , m_kind(kind)
    , m_container_id(container_id)
{
    VERIFY((kind == SessionKind::Container) == container_id.has_value());
    VERIFY(!container_id.has_value() || container_id->value != 0);
}

BrowsingSession::~BrowsingSession()
{
    // A session that a reset replaced outlives it until its views are gone, and the overrides by then are the new one's.
    if (m_kind == SessionKind::Private && Application::is_initialized()) {
        if (!Application::the().another_private_session_is_current(*this))
            Application::settings().forget_private_host_settings();
        ExtensionDownloads::private_session_did_end(m_id);
    }
    if (fetch_executor)
        fetch_executor->shutdown();
    IndexedDBRegistry::the().remove_session(m_id);
}

NonnullRefPtr<BrowsingSession> BrowsingSession::create(SessionKind kind, Optional<ContainerId> container_id)
{
    auto session = adopt_ref(*new BrowsingSession(kind, container_id));

    if (kind == SessionKind::Private) {
        session->cookie_jar = CookieJar::create(IsPrivate::Yes);
        session->storage_jar = StorageJar::create();
        session->blob_url_store = make<BlobURLStore>();
        if (auto store = FileSystemStore::create_temporary(); store.is_error())
            warnln("Unable to create a file system store for a private session: {}", store.error());
        else
            session->file_system_store = store.release_value();
        session->hsts_store = HSTSStore::create();
    }

    return session;
}

}
