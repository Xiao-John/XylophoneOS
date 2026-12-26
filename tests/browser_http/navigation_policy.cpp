// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../../src/ports/aurora_browser/network_policy.hpp"
#include <assert.h>
#include <initializer_list>
#include <stdio.h>
#include <string>
#include <string.h>

namespace {
using browser::load_kind;
using browser::load_result;

struct exchange {
    const char* target;
    unsigned status;
    const char* location = nullptr;
    int64_t elapsed = 1;
};

// Script only the transport. Production URL parsing, header parsing,
// redirects, deadline and byte accounting all run unmodified.
struct navigation_probe {
    browser::navigation_budget budget;
    int64_t time = 100;
    size_t received = 0;
    browser_http::url location{};

    void check(const char* start, std::initializer_list<exchange> exchanges, load_result expected,
               const char* destination = nullptr, load_kind kind = load_kind::document) {
        using browser_http::error;
        assert(browser::remote_location(start, strlen(start), nullptr, false, location) == error::ok);
        const auto due = budget.deadline ? budget.deadline :
            static_cast<uint64_t>(time) + browser::navigation_budget::duration_ns;
        auto step = exchanges.begin();
        auto fetch = [&](const browser_http::url& current, size_t capacity, uint64_t deadline,
                         browser_http::response& response, browser_http::url& supplied) {
            assert(step != exchanges.end());
            assert(deadline == due && browser::same_origin(current, location));
            const auto& reply = *step++;
            assert(!strcmp(current.target, reply.target));
            time += reply.elapsed;
            if (!reply.status) return false;
            std::string wire = "HTTP/1.1 " + std::to_string(reply.status) + " Reply\r\n";
            if (reply.location) wire += std::string("Location: ") + reply.location + "\r\n";
            wire += "Content-Length: 4\r\n\r\nbody";
            assert(wire.size() <= capacity);
            received += wire.size();
            supplied = current;
            return browser_http::parse_response(reinterpret_cast<const unsigned char*>(wire.data()),
                                                wire.size(), true, response) == error::ok;
        };
        browser_http::response response{};
        assert(browser::load_remote(budget, kind, 32768, location, response,
                                    [&] { return time; }, fetch) == expected);
        assert(step == exchanges.end());
        char formatted[browser_http::max_url + 1]{};
        assert(browser::format_location(location, formatted, sizeof(formatted)));
        assert(!strcmp(formatted, destination ? destination : start));
        if (expected == load_result::ok) assert(response.status == 200 && response.body_length == 4);
    }
};

void redirect_cases() {
    const char* source = "http://10.0.2.2:8000/old/page";
    navigation_probe plain;
    plain.check(source, {{"/old/page", 301, "../new/step"}, {"/new/step", 302, "index.html"},
                         {"/new/index.html", 303, "?v=1#anchor"}, {"/new/index.html?v=1", 307, "/next"},
                         {"/next", 308, "//10.0.2.2:8000/site/page"}, {"/site/page", 200}},
                load_result::ok, "http://10.0.2.2:8000/site/page");
    assert(plain.budget.requests == 6 && plain.budget.bytes == plain.received);
    browser_http::url resource{};
    assert(browser::remote_resource_location("theme.css", 9, plain.location, plain.location,
                                             resource) == browser_http::error::ok);
    assert(!strcmp(resource.target, "/site/theme.css"));
    plain.check("http://10.0.2.2:8000/site/theme.css", {{"/site/theme.css", 302, "new.css"}},
                load_result::rejected_redirect, nullptr, load_kind::resource);
    assert(plain.budget.requests == 7 && plain.budget.bytes == plain.received);
    navigation_probe secure;
    secure.check("https://test.example/start", {{"/start", 308, "https://TEST.EXAMPLE:443/news"},
                                                {"/news", 200}},
                 load_result::ok, "https://test.example/news");
    const char* denied_locations[] = {"http://test.example:443/plain", "https://test.example:444/other",
                                      "//elsewhere.example/", "file:/web/a", "#anchor", "", nullptr};
    for (const auto* blocked : denied_locations) {
        navigation_probe denied;
        denied.check("https://test.example/start", {{"/start", 302, blocked}}, load_result::rejected_redirect);
        assert(denied.budget.requests == 1);
    }
    const std::string excessive = "/" + std::string(browser_http::max_url - 1, 'a');
    navigation_probe{}.check(source, {{"/old/page", 302, excessive.c_str()}}, load_result::rejected_redirect);
    navigation_probe{}.check(source, {{"/old/page", 302, "/a"}, {"/a", 302, "/b"}, {"/b", 302, "/a"},
                                      {"/a", 302, "/b"}, {"/b", 302, "/a"}, {"/a", 302, "/b"}},
                             load_result::rejected_redirect);
    navigation_probe{}.check(source, {{"/old/page", 302, "/gone"}, {"/gone", 404}}, load_result::http_status);
    navigation_probe failed;
    failed.check(source, {{"/old/page", 307, "/lost"}, {"/lost", 0}}, load_result::transport_error);
    assert(failed.budget.bytes == failed.received + browser_http::max_headers + 32768 + 1);
    navigation_probe expired;
    expired.check(source, {{"/old/page", 302, "/late", 3000000000LL}}, load_result::request_budget);
    navigation_probe count;
    assert(count.budget.begin(count.time));
    count.budget.requests = count.budget.request_limit - 1;
    count.check(source, {{"/old/page", 302, "/last"}}, load_result::request_budget);
    navigation_probe bytes;
    assert(bytes.budget.begin(bytes.time));
    assert(bytes.budget.consume(bytes.budget.byte_limit - browser_http::max_headers - 16));
    bytes.check(source, {{"/old/page", 302, "/last"}}, load_result::byte_budget);
}
}

int main() {
    using browser_http::error;
    browser_http::url page{}, target{};
    const char* source = "http://10.0.2.2:8000/web/a.html";
    assert(browser::remote_location(source, strlen(source), nullptr, false, page) == error::ok);
    assert(browser::remote_location("../theme.css", 12, &page, true, target) == error::ok);
    assert(!strcmp(target.target, "/theme.css") && browser::same_origin(page, target));
    assert(browser::remote_location("?v=2#part", 9, &page, true, target) == error::ok);
    assert(!strcmp(target.target, "/web/a.html?v=2"));
    const char* denied[] = {"file:/web/start.html", "https://10.0.2.2/a", "http://10.0.2.3/a",
                            "http://10.0.2.2:8001/a", "//10.0.2.3/a", "javascript:alert(1)"};
    for (const char* item : denied)
        assert(browser::remote_location(item, strlen(item), &page, true, target) != error::ok);
    const char* other = "http://10.0.2.3/a";
    assert(browser::remote_location(other, strlen(other), &page, false, target) == error::ok);
    browser_http::url foreign_base = target;
    assert(browser::remote_resource_location("theme.css", 9, page, foreign_base, target) == error::unsupported);
    assert(browser::remote_resource_location("theme.css", 9, page, page, target) == error::ok);
    assert(browser::remote_resource_location(other, strlen(other), page, page, target) == error::unsupported);
    const char* bad_hosts[] = {"example.test", "010.0.2.2", "1.2.3", "1.2.3.256", "1.2.3.4.5", "", ".1.2.3", "0x7f.0.0.1"};
    for (const char* item : bad_hosts) assert(!browser::numeric_host(item));
    assert(browser::numeric_host("10.0.2.2") && browser::numeric_host("255.255.255.255"));
    char display[browser_http::max_url + 1]{};
    assert(browser::format_location(page, display, sizeof(display)) && !strcmp(display, source));
    assert(!browser::format_location(page, display, 8));
    const char* secure = "https://test.example/web/start.html";
    assert(browser::remote_location(secure, strlen(secure), nullptr, false, page) == error::ok);
    assert(browser::remote_resource_location("theme.css", 9, page, page, target) == error::ok);
    assert(browser::format_location(target, display, sizeof(display)) &&
           !strcmp(display, "https://test.example/web/theme.css"));
    const char* downgrade = "http://test.example:443/theme.css";
    assert(browser_http::parse_url(downgrade, strlen(downgrade), target) == error::ok);
    assert(!browser::same_origin(page, target));
    assert(browser::remote_resource_location(downgrade, strlen(downgrade), page, page, target) == error::unsupported);
    assert(browser::remote_resource_location("//other.example/theme.css", 25, page, page, target) == error::unsupported);
    target = page;
    memset(target.target, 'x', sizeof(target.target));
    assert(!browser::format_location(target, display, sizeof(display)));
    browser::navigation_budget budget;
    assert(!budget.begin(-1) && !budget.request(0));
    assert(!budget.begin(INT64_MAX));
    assert(budget.begin(100));
    const auto deadline = budget.deadline;
    for (unsigned i = 0; i < budget.request_limit; ++i) assert(budget.request(101));
    assert(!budget.request(101) && budget.deadline == deadline);
    assert(budget.begin(100) && !budget.request(static_cast<int64_t>(budget.deadline)));
    assert(budget.begin(100) && !budget.request(-1));
    assert(budget.consume(budget.byte_limit - 1));
    assert(!budget.consume(2) && budget.remaining_bytes() == 1);
    assert(budget.consume(1) && !budget.request(101));
    assert(budget.begin(100) && !budget.consume(SIZE_MAX));
    redirect_cases();
    puts("BROWSER_NETWORK_POLICY_PASS HTTP/HTTPS origins, hosts, document redirects and navigation budgets");
}
