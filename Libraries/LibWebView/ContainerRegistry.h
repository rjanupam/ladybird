/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Function.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/Export.h>

namespace WebView {

// Everything the profile keeps of a container but its data, which the container's own browsing session holds.
struct Container {
    ContainerId id;
    ByteString name;

    // NB: Firefox's names for its palette and its icons, so the settings page and, later, extensions that speak
    // them agree on what a container looks like.
    ByteString color;
    ByteString icon;

    // The sites that always open in the container, each of which has at most one. See ContainerSites.h for how they are
    // written.
    Vector<ByteString> sites {};
};

enum class ContainerChange : u8 {
    Created,
    Updated,
    SitesChanged,
    Moved,
    Removed,
};

// The containers the user made, kept in the profile so that they outlive a run. The registry only names them:
// the caller closes a removed container's tabs and wipes its data before calling remove_container().
// NB: Each change is saved before it takes effect, so a change that could not be saved is not made at all.
class WEBVIEW_API ContainerRegistry {
public:
    AK_ALLOC_WITH_KMALLOC;

    // NB: A file that cannot be read leaves the registry empty rather than failing, so a damaged file never keeps the
    //     browser from starting. The IDs it had may then be handed out again, so the caller wipes whatever data is
    //     left under a new container's ID before its session first opens.
    static NonnullOwnPtr<ContainerRegistry> create(ByteString const& config_directory);

    Vector<Container> const& containers() const { return m_containers; }
    Container const* container(ContainerId) const;

    // NB: A new container takes an ID no container had before, so a container removed and made again under the
    // same name never shows up as the old one to anything that still holds the old ID.
    ErrorOr<Container> create_container(ByteString name, ByteString color, ByteString icon);
    ErrorOr<void> update_container(ContainerId, ByteString name, ByteString color, ByteString icon);
    // Moves the containers, in the order given, to the position among the others, or to the end.
    ErrorOr<void> move_containers(ReadonlySpan<ContainerId>, Optional<size_t> position);
    ErrorOr<void> remove_container(ContainerId);

    // The container that the host always opens in, on any port. A site covers subdomains only if it says so, as they
    // often are different services, which the user may want in different containers.
    Optional<ContainerId> container_of_site(StringView host) const;
    // Takes the site away from the container it had, if any. With no container, it opens wherever it is opened from.
    ErrorOr<void> assign_site(ByteString site, Optional<ContainerId>);

    // Called once a change took effect, with the container as it is now, or as it was before it was removed.
    Function<void(ContainerChange, Container const&)> on_change;

private:
    explicit ContainerRegistry(ByteString path);

    ErrorOr<void> load();
    ErrorOr<void> save(Vector<Container> const&, u32 next_id) const;
    ErrorOr<void> commit(Vector<Container>, u32 next_id, ContainerChange, Container const&);
    Optional<size_t> index_of(ContainerId) const;
    // The container that lists this very site, rather than one that covers it.
    Optional<ContainerId> container_listing_site(StringView site) const;

    ByteString m_path;
    Vector<Container> m_containers;
    u32 m_next_id { 1 };
};

}
