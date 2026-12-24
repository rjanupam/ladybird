/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Format.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/LexicalPath.h>
#include <AK/NumericLimits.h>
#include <AK/StdLibExtras.h>
#include <LibWebCommon/WebView/ContainerSites.h>
#include <LibWebView/ContainerRegistry.h>
#include <LibWebView/Utilities.h>

namespace WebView {

static constexpr StringView default_container_color = "blue"sv;
static constexpr StringView default_container_icon = "fingerprint"sv;

ContainerRegistry::ContainerRegistry(ByteString path)
    : m_path(move(path))
{
}

NonnullOwnPtr<ContainerRegistry> ContainerRegistry::create(ByteString const& config_directory)
{
    auto registry = adopt_own(*new ContainerRegistry(LexicalPath::join(config_directory, "Containers.json"sv).string()));
    if (auto result = registry->load(); result.is_error()) {
        warnln("Unable to read the containers from {}, so there are none this run: {}", registry->m_path, result.error());
        registry->m_containers.clear();
        registry->m_next_id = 1;
    }
    return registry;
}

ErrorOr<void> ContainerRegistry::load()
{
    auto json = TRY(read_json_file(m_path));

    // NB: The highest ID ever handed out is kept apart from the containers themselves, as the container that had it
    //     may since have been removed.
    if (auto next_id = json.get_u32("next_id"sv); next_id.has_value() && *next_id > m_next_id)
        m_next_id = *next_id;

    auto containers = json.get_array("containers"sv);
    if (!containers.has_value())
        return {};

    containers->for_each([&](JsonValue const& value) {
        if (!value.is_object())
            return;
        auto const& object = value.as_object();

        auto id = object.get_u32("id"sv);
        auto name = object.get_string("name"sv);
        if (!id.has_value() || *id == 0 || !name.has_value() || name->is_empty())
            return;
        if (container({ *id }))
            return;

        Vector<ByteString> sites;
        if (auto stored_sites = object.get_array("sites"sv); stored_sites.has_value()) {
            stored_sites->for_each([&](JsonValue const& value) {
                if (!value.is_string() || value.as_string().is_empty())
                    return;
                auto site = value.as_string().to_byte_string();
                if (!container_listing_site(site).has_value() && !sites.contains_slow(site))
                    sites.append(move(site));
            });
        }

        auto color = object.get_string("color"sv);
        auto icon = object.get_string("icon"sv);

        m_containers.append({
            .id = { .value = *id },
            .name = name->to_byte_string(),
            .color = color.has_value() ? color->to_byte_string() : ByteString { default_container_color },
            .icon = icon.has_value() ? icon->to_byte_string() : ByteString { default_container_icon },
            .sites = move(sites),
        });
        if (*id >= m_next_id)
            m_next_id = *id + 1;
    });

    return {};
}

ErrorOr<void> ContainerRegistry::save(Vector<Container> const& containers_to_save, u32 next_id) const
{
    JsonArray containers;
    for (auto const& container : containers_to_save) {
        JsonObject object;
        object.set("id"sv, container.id.value);
        object.set("name"sv, container.name.view());
        object.set("color"sv, container.color.view());
        object.set("icon"sv, container.icon.view());
        if (!container.sites.is_empty()) {
            JsonArray sites;
            for (auto const& site : container.sites)
                TRY(sites.append(site.view()));
            object.set("sites"sv, move(sites));
        }
        TRY(containers.append(move(object)));
    }

    JsonObject root;
    root.set("next_id"sv, next_id);
    root.set("containers"sv, move(containers));
    TRY(write_json_file(m_path, root));
    return {};
}

ErrorOr<void> ContainerRegistry::commit(Vector<Container> containers, u32 next_id, ContainerChange change, Container const& changed_container)
{
    TRY(save(containers, next_id));
    m_containers = move(containers);
    m_next_id = next_id;
    if (on_change)
        on_change(change, changed_container);
    return {};
}

Optional<size_t> ContainerRegistry::index_of(ContainerId id) const
{
    for (size_t i = 0; i < m_containers.size(); ++i) {
        if (m_containers[i].id == id)
            return i;
    }
    return {};
}

Container const* ContainerRegistry::container(ContainerId id) const
{
    auto index = index_of(id);
    if (!index.has_value())
        return nullptr;
    return &m_containers[*index];
}

Optional<ContainerId> ContainerRegistry::container_of_site(StringView host) const
{
    if (auto const* container = find_container_of_host(m_containers, host).container)
        return container->id;
    return {};
}

Optional<ContainerId> ContainerRegistry::container_listing_site(StringView site) const
{
    for (auto const& container : m_containers) {
        if (container.sites.contains_slow(site))
            return container.id;
    }
    return {};
}

ErrorOr<void> ContainerRegistry::assign_site(ByteString site, Optional<ContainerId> id)
{
    if (site.is_empty() || site == container_site_wildcard)
        return Error::from_string_literal("A site needs a host");
    auto previous_id = container_listing_site(site);
    if (previous_id == id)
        return {};

    auto containers = m_containers;
    Container changed_container;
    if (previous_id.has_value()) {
        auto& previous = containers[*index_of(*previous_id)];
        previous.sites.remove_first_matching([&](auto const& other) { return other == site; });
        changed_container = previous;
    }
    if (id.has_value()) {
        auto index = index_of(*id);
        if (!index.has_value())
            return Error::from_string_literal("No such container");
        containers[*index].sites.append(move(site));
        changed_container = containers[*index];
    }
    return commit(move(containers), m_next_id, ContainerChange::SitesChanged, changed_container);
}

ErrorOr<Container> ContainerRegistry::create_container(ByteString name, ByteString color, ByteString icon)
{
    if (name.is_empty())
        return Error::from_string_literal("A container needs a name");
    if (m_next_id == NumericLimits<u32>::max())
        return Error::from_string_literal("No container IDs are left");

    Container container {
        .id = { .value = m_next_id },
        .name = move(name),
        .color = color.is_empty() ? ByteString { default_container_color } : move(color),
        .icon = icon.is_empty() ? ByteString { default_container_icon } : move(icon),
    };

    auto containers = m_containers;
    containers.append(container);
    TRY(commit(move(containers), m_next_id + 1, ContainerChange::Created, container));
    return container;
}

ErrorOr<void> ContainerRegistry::update_container(ContainerId id, ByteString name, ByteString color, ByteString icon)
{
    if (name.is_empty())
        return Error::from_string_literal("A container needs a name");

    auto index = index_of(id);
    if (!index.has_value())
        return Error::from_string_literal("No such container");

    auto containers = m_containers;
    containers[*index].name = move(name);
    containers[*index].color = color.is_empty() ? ByteString { default_container_color } : move(color);
    containers[*index].icon = icon.is_empty() ? ByteString { default_container_icon } : move(icon);
    auto changed_container = containers[*index];
    return commit(move(containers), m_next_id, ContainerChange::Updated, changed_container);
}

ErrorOr<void> ContainerRegistry::move_containers(ReadonlySpan<ContainerId> ids, Optional<size_t> position)
{
    if (ids.is_empty())
        return {};
    auto containers = m_containers;
    Vector<Container> moved;
    for (auto const& id : ids) {
        auto index = containers.find_first_index_if([&](auto const& container) { return container.id == id; });
        if (!index.has_value())
            return Error::from_string_literal("No such container");
        moved.append(containers.take(*index));
    }
    auto insertion_index = position.value_or(containers.size());
    if (insertion_index > containers.size())
        return Error::from_string_literal("No such position");
    auto first_moved_container = moved.first();
    for (auto& container : moved)
        containers.insert(insertion_index++, move(container));
    return commit(move(containers), m_next_id, ContainerChange::Moved, first_moved_container);
}

ErrorOr<void> ContainerRegistry::remove_container(ContainerId id)
{
    auto index = index_of(id);
    if (!index.has_value())
        return Error::from_string_literal("No such container");

    auto containers = m_containers;
    auto removed_container = containers.take(*index);
    return commit(move(containers), m_next_id, ContainerChange::Removed, removed_container);
}

}
