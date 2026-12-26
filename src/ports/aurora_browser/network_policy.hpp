// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "../browser_http/http.hpp"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Pure navigation policy, shared by the Qt provider and host regression tests.
// Device, connection and address authority remains with the authenticated service.
namespace browser {
inline bool same_origin(const browser_http::url& left, const browser_http::url& right) {
    return left.protocol == right.protocol && left.port == right.port && !strcmp(left.host, right.host);
}

inline bool numeric_host(const char* host) {
    if (!host) return false;
    for (unsigned part = 0; part < 4; ++part) {
        unsigned value = 0, digits = 0;
        const char* start = host;
        while (*host >= '0' && *host <= '9') {
            if (++digits > 3) return false;
            value = value * 10 + static_cast<unsigned>(*host++ - '0');
        }
        if (!digits || value > 255 || (digits > 1 && *start == '0')) return false;
        if (part != 3) { if (*host++ != '.') return false; }
        else if (*host) return false;
    }
    return true;
}

inline browser_http::error remote_location(const char* reference, size_t length,
                                           const browser_http::url* base,
                                           bool resource, browser_http::url& output) {
    browser_http::url candidate{};
    const auto result = base ? browser_http::resolve(*base, reference, length, candidate)
                             : browser_http::parse_url(reference, length, candidate);
    if (result != browser_http::error::ok) return result;
    if ((candidate.protocol == browser_http::scheme::http && !numeric_host(candidate.host)) ||
        (resource && (!base || !same_origin(*base, candidate))))
        return browser_http::error::unsupported;
    output = candidate;
    return browser_http::error::ok;
}

inline browser_http::error remote_resource_location(const char* reference, size_t length,
        const browser_http::url& document, const browser_http::url& base,
        browser_http::url& output) {
    if (!same_origin(document, base)) return browser_http::error::unsupported;
    return remote_location(reference, length, &base, true, output);
}

inline bool format_location(const browser_http::url& input, char* output, size_t capacity) {
    if (!output || !capacity || !memchr(input.host, 0, sizeof(input.host)) ||
        !memchr(input.target, 0, sizeof(input.target)) || !input.port ||
        (input.protocol == browser_http::scheme::http && !numeric_host(input.host))) return false;
    // A valid URL can use fewer bytes than max_url for the target: the authority
    // and optional port count toward the same bound in the existing parser.
    const char* protocol = input.protocol == browser_http::scheme::https ? "https" : "http";
    const int size = input.port == browser_http::default_port(input.protocol)
        ? snprintf(output, capacity, "%s://%s%s", protocol, input.host, input.target)
        : snprintf(output, capacity, "%s://%s:%u%s", protocol, input.host,
                   static_cast<unsigned>(input.port), input.target);
    if (size <= 0 || static_cast<size_t>(size) >= capacity) return false;
    browser_http::url checked{};
    return browser_http::parse_url(output, static_cast<size_t>(size), checked) == browser_http::error::ok &&
           checked.protocol == input.protocol;
}

struct navigation_budget {
    static constexpr uint64_t duration_ns = 3000000000ull;
    static constexpr unsigned request_limit = 17; // Includes redirects, CSS and images.
    static constexpr size_t byte_limit = 2u * 1024u * 1024u;
    uint64_t deadline = 0;
    unsigned requests = 0;
    size_t bytes = 0;

    bool begin(int64_t now) {
        *this = {};
        if (now < 0 || static_cast<uint64_t>(now) > uint64_t(INT64_MAX) - duration_ns) return false;
        deadline = static_cast<uint64_t>(now) + duration_ns;
        return true;
    }
    bool request(int64_t now) {
        if (!deadline || now < 0 || static_cast<uint64_t>(now) >= deadline ||
            requests >= request_limit || bytes >= byte_limit) return false;
        ++requests;
        return true;
    }
    bool consume(size_t amount) {
        if (amount > byte_limit - bytes) return false;
        bytes += amount;
        return true;
    }
    size_t remaining_bytes() const { return byte_limit - bytes; }
};

enum class load_kind { resource, document };
enum class load_result {
    ok, request_budget, byte_budget, oversized_response, transport_error,
    rejected_origin, rejected_redirect, http_status
};

// Fetch exactly one response per call, so HTTP and HTTPS spend the same
// navigation-wide budget. Publish the new URL only after the final 2xx.
template<class clock_fn, class fetch_fn>
load_result load_remote(navigation_budget& budget, load_kind kind, int limit,
                        browser_http::url& location, browser_http::response& response,
                        clock_fn now, fetch_fn fetch_one) {
    auto current = location;
    unsigned redirects = 0;
    for (;;) {
        const int64_t start = now();
        if ((!budget.deadline && !budget.begin(start)) || !budget.request(start))
            return load_result::request_budget;
        if (limit < 0 || budget.remaining_bytes() <= browser_http::max_headers + 1)
            return load_result::byte_budget;
        const size_t body_limit = static_cast<size_t>(limit) < browser_http::max_body
            ? static_cast<size_t>(limit) : browser_http::max_body;
        const size_t wanted = browser_http::max_headers + body_limit;
        const size_t capacity = wanted < budget.remaining_bytes() - 1
            ? wanted : budget.remaining_bytes() - 1;
        // Reserve the extra EOF probe too. Uncertain transfers spend their
        // entire reservation, including failed optional resources.
        const size_t reservation = capacity + 1;
        if (!budget.consume(reservation)) return load_result::byte_budget;
        browser_http::url supplied{};
        response = {};
        if (!fetch_one(current, capacity, budget.deadline, response, supplied))
            return load_result::transport_error;
        if (response.body_offset > capacity || response.body_length > capacity - response.body_offset ||
            response.body_length > body_limit)
            return load_result::oversized_response;
        budget.bytes -= reservation - (response.body_offset + response.body_length);
        const int64_t finish = now();
        if (finish < 0 || static_cast<uint64_t>(finish) >= budget.deadline)
            return load_result::request_budget;
        if (!same_origin(current, supplied) || strcmp(current.target, supplied.target))
            return load_result::rejected_origin;
        if (response.status >= 200 && response.status < 300) {
            location = current;
            return load_result::ok;
        }
        if (!browser_http::is_redirect(response.status)) return load_result::http_status;
        browser_http::url next{};
        char formatted[browser_http::max_url + 1]{};
        if (kind != load_kind::document ||
            browser_http::redirect(current, response, redirects, next) != browser_http::error::ok ||
            !same_origin(location, next) || !strcmp(current.target, next.target) ||
            !format_location(next, formatted, sizeof(formatted)))
            return load_result::rejected_redirect;
        current = next;
    }
}
}
