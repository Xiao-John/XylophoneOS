// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <cstddef>
#include <cstdint>

namespace clarke {

// Qt and WebCore have independent header environments. Only this small value
// type crosses the thread boundary. No QObject or DOM pointer crosses it.
enum class action { resize, focus, scroll, press, release, key_down, key_up };
struct request {
    action type;
    int first;
    int second = 0;
};

class page {
public:
    page();
    ~page();
    page(const page&) = delete;
    page& operator=(const page&) = delete;

    bool load(const char* file, int width, int height);
    bool ready() const;
    bool refresh();
    bool handle(request);
    bool cycle(bool& redraw);
    bool paint(int width, int height, uint32_t* pixels, size_t count);
    int offset() const;
    int limit() const;
    bool focused() const;

private:
    struct state;
    state* engine_;
};

} // namespace clarke
