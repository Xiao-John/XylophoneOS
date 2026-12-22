// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "root_path.hpp"
#include <string.h>
namespace xos::mwh {
bool root_name(const char *input, char *output, u32 capacity) {
    if (!input || input[0] != '/')
        return false;
    const u32 prefix = static_cast<u32>(strlen(root_path));
    u32 used = prefix;
    if (prefix + 2 >= capacity)
        return false;
    memcpy(output, root_path, prefix);
    for (u32 i = 1; input[i];) {
        while (input[i] == '/')
            ++i;
        if (!input[i])
            break;
        u32 first = i;
        while (input[i] && input[i] != '/')
            ++i;
        u32 n = i - first;
        if (n == 1 && input[first] == '.')
            continue;
        if (n == 2 && input[first] == '.' && input[first + 1] == '.')
            return false;
        if (n > capacity - used - 2)
            return false;
        output[used++] = '/';
        memcpy(output + used, input + first, n);
        used += n;
    }
    output[used] = 0;
    return true;
}
} // namespace xos::mwh
