/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibWebCommon/WebView/ContainerSites.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Containers.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>

#include <QApplication>
#include <QPointer>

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

Optional<u32> Containers::if_not_removed(Optional<u32> id)
{
    if (id.has_value() && !the().find(*id))
        return {};
    return id;
}

Optional<String> Containers::site_of(URL::URL const& url)
{
    if (!url.scheme().is_one_of("http"sv, "https"sv))
        return {};
    return MUST(String::from_utf8(url.serialized_host()));
}

Optional<Containers::SiteAssignment> Containers::assignment_of_host(String const& host) const
{
    auto match = WebView::find_container_of_host(m_containers, host);
    if (!match.container)
        return {};
    return SiteAssignment {
        .container_id = match.container->id,
        .site = *match.site,
        .includes_subdomains = match.site->bytes_as_string_view().starts_with(WebView::container_site_wildcard),
    };
}

Optional<String> Containers::site_with_subdomains_of(URL::URL const& url)
{
    if (!site_of(url).has_value() || !url.host().has_value())
        return {};
    return url.host()->registrable_domain().map([](auto const& domain) {
        return MUST(String::formatted("{}{}", WebView::container_site_wildcard, domain));
    });
}

static bool any_tab_is_in_container(u32 id)
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = qobject_cast<BrowserWindow*>(widget);
        if (!window)
            continue;
        // NB: for_each_tab() skips the tabs that haven't loaded.
        for (int i = 0; i < window->tab_count(); ++i) {
            if (window->tab_at(i)->container_id() == id)
                return true;
        }
    }
    return false;
}

// NB: An extension can remove a container that has tabs. The Hub closes those that it knows, which are those that loaded.
static void close_unloaded_tabs_of_removed_containers()
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        QPointer<BrowserWindow> window = qobject_cast<BrowserWindow*>(widget);
        for (int i = window ? window->tab_count() - 1 : -1; window && i >= 0; --i) {
            auto* tab = window->tab_at(i);
            if (!tab->is_loaded() && tab->container_id().has_value() && !Containers::the().find(*tab->container_id()))
                window->close_tab_without_keeping_it(i);
        }
    }
}

void Containers::did_change(Vector<Hub::ContainerDescription> containers)
{
    m_containers = move(containers);
    close_unloaded_tabs_of_removed_containers();
    emit changed();
}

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
    if (any_tab_is_in_container(id))
        return false;
    return HubConnection::the().remove_container(id);
}

bool Containers::assign_site(String const& site, Optional<u32> id)
{
    return HubConnection::the().assign_site_to_container(site, id);
}

}
