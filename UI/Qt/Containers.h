/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <Hub/HubClientEndpoint.h>
#include <LibURL/URL.h>

#include <QColor>
#include <QObject>
#include <QString>

namespace Ladybird {

// The containers the user made, as the UI shows them. The Hub keeps them, and tells the UI whenever they change.
class Containers final : public QObject {
    Q_OBJECT

public:
    static Containers& the();

    Vector<Hub::ContainerDescription> const& all() const { return m_containers; }
    Hub::ContainerDescription const* find(u32 id) const;
    // NB: A tab that a session or the list of closed tabs kept may name a container that was removed since. It opens in
    //     no container, as the data it had there is gone.
    static Optional<u32> if_not_removed(Optional<u32> id);

    Optional<u32> create(QString const& name, StringView color);
    bool update(u32 id, QString const& name, StringView color);
    // NB: Refused while any tab is in the container, also one that waits to load.
    bool remove(u32 id);

    // The host that the containers know the site of the URL by. Only a page of the web is on a site.
    static Optional<String> site_of(URL::URL const&);
    // The container that the host always opens in, and the site that says so: the host, or a domain that it is under.
    struct SiteAssignment {
        u32 container_id { 0 };
        String site;
        bool includes_subdomains { false };
    };
    Optional<SiteAssignment> assignment_of_host(String const& host) const;
    // The site that covers the whole domain that the URL is under. An address or a name like localhost has none.
    static Optional<String> site_with_subdomains_of(URL::URL const&);
    // Has the site always open in the container, or with none, wherever it is opened from.
    bool assign_site(String const& site, Optional<u32> id);

    // Asks the Hub for the containers, such as at startup.
    void refresh();
    void did_change(Vector<Hub::ContainerDescription>);

    // The colours a container can take, by Firefox's names.
    static ReadonlySpan<StringView> color_names();
    static QColor color(StringView name);
    static QColor color_of(u32 id);

signals:
    void changed();

private:
    Containers() = default;

    Vector<Hub::ContainerDescription> m_containers;
};

}
