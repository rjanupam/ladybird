/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/NumericLimits.h>
#include <AK/Optional.h>
#include <AK/StringView.h>
#include <AK/Types.h>

namespace WebView {

// A site that always opens in a container is an exact host, such as "example.com", or a domain with all of its
// subdomains, written "*.example.com", which covers example.com too.
static constexpr StringView container_site_wildcard = "*."sv;

// How closely the site fits the host, or nothing if it doesn't cover it. An exact host fits best, then the longest
// domain, so a subdomain can have another container than the rest of its domain.
inline Optional<size_t> container_site_specificity(StringView site, StringView host)
{
    if (site == host)
        return NumericLimits<size_t>::max();
    if (!site.starts_with(container_site_wildcard))
        return {};
    auto domain = site.substring_view(container_site_wildcard.length());
    // NB: With its dot, the domain matches whole labels only: "*.example.com" does not cover notexample.com.
    if (domain.is_empty() || (host != domain && !host.ends_with(site.substring_view(1))))
        return {};
    return domain.length();
}

template<typename Container, typename Site>
struct ContainerSiteMatch {
    Container const* container { nullptr };
    Site const* site { nullptr };
};

// The container that the host always opens in, and the site that says so. Both are null if there is none.
template<typename Containers>
auto find_container_of_host(Containers const& containers, StringView host)
{
    using Container = Containers::ValueType;
    using Site = decltype(Container::sites)::ValueType;
    ContainerSiteMatch<Container, Site> match;
    size_t best = 0;
    for (auto const& container : containers) {
        for (auto const& site : container.sites) {
            if (auto specificity = container_site_specificity(site, host); specificity.has_value() && *specificity > best) {
                best = *specificity;
                match = { &container, &site };
            }
        }
    }
    return match;
}

}
