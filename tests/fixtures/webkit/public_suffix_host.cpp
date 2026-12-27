// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "public_suffix.hpp"
#include <cstdio>
#include <string_view>

using namespace std::literals;
using clarke::suffix::is_public;
using clarke::suffix::registrable;

int main()
{
    for (auto suffix : { "com", "co.uk", "github.io", "ck", "foo.ck", "foo.kobe.jp",
                          "k12.ak.us", "xn--55qx5d.cn", "栃木.jp", "com." }) {
        if (!is_public(suffix) || !registrable(suffix).empty())
            return 1;
    }
    for (auto malformed : { ""sv, "."sv, ".."sv, "a..uk"sv, "a.uk.."sv, "a.uk\0.uk"sv }) {
        if (is_public(malformed) || !registrable(malformed).empty())
            return 2;
    }
    struct site {
        std::string_view name;
        std::string_view domain;
    };
    constexpr site cases[] {
        { "single", "" },
        { "www.a.co.uk", "a.co.uk" },
        { "docs.test.github.io", "test.github.io" },
        { "www.ck", "www.ck" },
        { "x.www.ck", "www.ck" },
        { "x.foo.ck", "x.foo.ck" },
        { "x.city.kobe.jp", "city.kobe.jp" },
        { "x.foo.kobe.jp", "x.foo.kobe.jp" },
        { "x.site.栃木.jp", "site.栃木.jp" },
        { "x.xn--85x722f.xn--55qx5d.cn", "xn--85x722f.xn--55qx5d.cn" },
        { "x.any.test", "any.test" },
        { "www.site.com.", "site.com." },
        { ".sub.site.org", "site.org" },
    };
    for (auto [name, expected] : cases) {
        if (is_public(name) || registrable(name) != expected)
            return 3;
    }
    std::puts("XOS_WEBCORE_PSL_HOST_PASS exact wildcard exception idn private unknown malformed");
    return 0;
}
