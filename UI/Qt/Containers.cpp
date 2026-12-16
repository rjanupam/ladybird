/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <UI/Qt/Containers.h>
#include <UI/Qt/StringUtils.h>

#ifdef LADYBIRD_HUB_IN_OWN_PROCESS
#    include <UI/Qt/HubConnection.h>
#else
#    include <LibWebView/Application.h>
#endif

namespace Ladybird {

struct NamedColor {
    StringView name;
    QRgb rgb;
};

// NB: Firefox's palette for containers, so that what extensions say about a container's colour means the same here.
static constexpr Array named_colors {
    NamedColor { "blue"sv, 0x37adff },
    NamedColor { "turquoise"sv, 0x00c79a },
    NamedColor { "green"sv, 0x51cd00 },
    NamedColor { "yellow"sv, 0xffcb00 },
    NamedColor { "orange"sv, 0xff9f00 },
    NamedColor { "red"sv, 0xff613d },
    NamedColor { "pink"sv, 0xff4bda },
    NamedColor { "purple"sv, 0xaf51f5 },
    NamedColor { "toolbar"sv, 0x7c7c7d },
};

static constexpr auto color_name_list = [] {
    Array<StringView, named_colors.size()> names;
    for (size_t i = 0; i < named_colors.size(); ++i)
        names[i] = named_colors[i].name;
    return names;
}();

Containers& Containers::the()
{
    static Containers containers;
    return containers;
}

ReadonlySpan<StringView> Containers::color_names()
{
    return color_name_list.span();
}

QColor Containers::color(StringView name)
{
    for (auto const& named_color : named_colors) {
        if (named_color.name == name)
            return QColor { named_color.rgb };
    }
    return QColor { named_colors[0].rgb };
}

QColor Containers::color_of(u32 id)
{
    if (auto const* container = the().find(id))
        return color(container->color);
    return color(named_colors.last().name);
}

Hub::ContainerDescription const* Containers::find(u32 id) const
{
    for (auto const& container : m_containers) {
        if (container.id == id)
            return &container;
    }
    return nullptr;
}

void Containers::did_change(Vector<Hub::ContainerDescription> containers)
{
    m_containers = move(containers);
    emit changed();
}

#ifdef LADYBIRD_HUB_IN_OWN_PROCESS

void Containers::refresh()
{
    did_change(HubConnection::the().containers());
}

Optional<u32> Containers::create(QString const& name, StringView color)
{
    // NB: The Hub tells every UI of the change, this one included.
    return HubConnection::the().create_container(ak_string_from_qstring(name), MUST(String::from_utf8(color)), "fingerprint"_string);
}

bool Containers::update(u32 id, QString const& name, StringView color)
{
    auto const* container = find(id);
    auto icon = container ? container->icon : "fingerprint"_string;
    return HubConnection::the().update_container(id, ak_string_from_qstring(name), MUST(String::from_utf8(color)), move(icon));
}

bool Containers::remove(u32 id)
{
    return HubConnection::the().remove_container(id);
}

#else

static Vector<Hub::ContainerDescription> descriptions_from_registry()
{
    Vector<Hub::ContainerDescription> descriptions;
    for (auto const& container : WebView::Application::container_registry().containers()) {
        descriptions.append({
            .id = container.id.value,
            .name = MUST(String::from_byte_string(container.name)),
            .color = MUST(String::from_byte_string(container.color)),
            .icon = MUST(String::from_byte_string(container.icon)),
        });
    }
    return descriptions;
}

void Containers::refresh()
{
    did_change(descriptions_from_registry());
}

Optional<u32> Containers::create(QString const& name, StringView color)
{
    auto container = WebView::Application::the().create_container(ak_byte_string_from_qstring(name), color, "fingerprint"sv);
    if (container.is_error())
        return {};
    refresh();
    return container.value().id.value;
}

bool Containers::update(u32 id, QString const& name, StringView color)
{
    auto& registry = WebView::Application::container_registry();
    auto container_id = WebView::ContainerId { .value = id };
    auto const* container = registry.container(container_id);
    if (!container)
        return false;
    auto icon = container->icon;
    if (registry.rename_container(container_id, ak_byte_string_from_qstring(name)).is_error())
        return false;
    if (registry.set_container_appearance(container_id, color, move(icon)).is_error())
        return false;
    refresh();
    return true;
}

bool Containers::remove(u32 id)
{
    if (WebView::Application::the().remove_container({ .value = id }).is_error())
        return false;
    refresh();
    return true;
}

#endif

}
