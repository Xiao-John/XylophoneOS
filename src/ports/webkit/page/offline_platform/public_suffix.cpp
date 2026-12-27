// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "public_suffix.hpp"

#include <cstddef>

// Unchanged files from the locked QtBase libpsl snapshot. Keep its symbols
// private in case another part of the program also contains QtNetwork.
namespace {
#include "psl_data.cpp"
#include "src/lookup_string_in_fixed_set.c"
#undef CHECK_LT

constexpr int exception_rule = 1;
constexpr int wildcard_rule = 2;

int lookup(std::string_view name)
{
    if (!GetUtfMode(kDafsa, sizeof(kDafsa)))
        return -1;
    return LookupStringInFixedSet(kDafsa, sizeof(kDafsa), name.data(), name.size());
}

bool has_rule(int flags, int rule)
{
    return flags >= 0 && (flags & rule);
}

bool is_suffix(std::string_view name, int flags)
{
    if (has_rule(flags, exception_rule))
        return false;
    auto dot = name.find('.');
    if (dot == name.npos)
        return flags >= 0;
    if (flags >= 0 && !has_rule(flags, wildcard_rule))
        return true;
    return has_rule(lookup(name.substr(dot + 1)), wildcard_rule);
}

bool valid(std::string_view name)
{
    return !name.empty() && name.front() != '.' && name.back() != '.'
        && name.find("..") == name.npos && name.find('\0') == name.npos;
}
}

namespace clarke::suffix {

bool is_public(std::string_view name)
{
    if (!name.empty() && name.back() == '.')
        name.remove_suffix(1);
    return valid(name) && is_suffix(name, lookup(name));
}

std::string_view registrable(std::string_view host)
{
    while (!host.empty() && host.front() == '.')
        host.remove_prefix(1);
    const bool absolute = !host.empty() && host.back() == '.';
    auto name = host.substr(0, host.size() - absolute);
    if (!valid(name))
        return { };

    // Inspect longest candidates first. An exception such as city.kobe.jp
    // is itself registrable, even if the parent is only a wildcard entry.
    std::string_view parent;
    for (;;) {
        const int flags = lookup(name);
        if (has_rule(flags, exception_rule))
            return host.substr(host.size() - name.size() - absolute);
        auto dot = name.find('.');
        if (dot == name.npos || is_suffix(name, flags))
            return parent; // The implicit '*' rule also covers unlisted TLDs.
        parent = host.substr(host.size() - name.size() - absolute);
        name.remove_prefix(dot + 1);
    }
}

}
