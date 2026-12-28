// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Ordinary Linux application. Only the Ubuntu XCB and glibc headers are used.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <xcb/xcb.h>

#define mark(text) ((void)write(STDOUT_FILENO, text "\n", sizeof(text)))

struct geometry { int16_t x, y; uint16_t w, h; };
static const struct geometry initial = {96, 88, 320, 200}, moved = {427, 46, 320, 200},
                             wide = {52, 32, 413, 245}, compact = {52, 32, 239, 151};
enum { canvas = 0x142338, coral = 0xf26052, mint = 0x20c798, paper = 0xf2f6ff };

static int checked(xcb_connection_t *connection, xcb_void_cookie_t request) {
    xcb_generic_error_t *error = xcb_request_check(connection, request);
    if (error) {
        free(error);
        return 0;
    }
    return !xcb_connection_has_error(connection);
}

static int draw(xcb_connection_t *connection, xcb_window_t window, xcb_gcontext_t gc,
                struct geometry frame, int active) {
    // The card and progress rail change together. The X11 glyphs stay bright.
    const xcb_rectangle_t card[] = {{16, 16, frame.w - 32, frame.h - 58},
                                    {16, frame.h - 26, active ? frame.w - 32 : 96, 10}};
    const uint32_t color = active ? mint : coral;
    xcb_void_cookie_t set = xcb_change_gc_checked(connection, gc, XCB_GC_FOREGROUND, &color);
    xcb_void_cookie_t fill = xcb_poly_fill_rectangle_checked(connection, window, gc, 2, card);
    static const char *const rows[] = {
        "10001 00100 00100",
        "10001 01100 01100",
        "01010 00100 00100",
        "00100 00100 00100",
        "01010 00100 00100",
        "10001 00100 00100",
        "10001 11111 11111"
    };
    xcb_rectangle_t glyphs[7 * 17];
    unsigned count = 0;
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 17; ++x)
            if (rows[y][x] == '1')
                glyphs[count++] = (xcb_rectangle_t){(frame.w - 204) / 2 + x * 12,
                                                     (frame.h - 110) / 2 + y * 12, 12, 12};
    const uint32_t white = paper;
    xcb_void_cookie_t ink = xcb_change_gc_checked(connection, gc, XCB_GC_FOREGROUND, &white);
    xcb_void_cookie_t text = xcb_poly_fill_rectangle_checked(connection, window, gc, count, glyphs);
    // One reply fences the complete group. Check errors even for void requests.
    xcb_get_input_focus_reply_t *reply = xcb_get_input_focus_reply(
        connection, xcb_get_input_focus(connection), NULL);
    int focused = reply && reply->focus == window;
    free(reply);
    return focused && checked(connection, set) && checked(connection, fill)
        && checked(connection, ink) && checked(connection, text);
}

static int upload(xcb_connection_t *connection, xcb_window_t window, xcb_gcontext_t gc) {
    // The first odd-width image crosses multiple transport and compositor
    // tiles. Overlap one corner, clip against all four edges, and include an
    // entirely invisible request. The final region changes pixel (0, 0).
    static const struct { int16_t x, y; uint16_t w, h; } regions[] = {
        {21, 27, 65, 61}, {64, 58, 41, 35}, {302, 186, 37, 28},
        {-90, 230, 21, 9}, {-7, -5, 35, 23}
    };
    static uint8_t pixels[65 * 61 * 4];
    for (unsigned i = 0; i < sizeof(regions) / sizeof(regions[0]); ++i) {
        const unsigned w = regions[i].w, h = regions[i].h;
        for (unsigned y = 0; y < h; ++y) {
            for (unsigned x = 0; x < w; ++x) {
                uint8_t *p = pixels + 4 * (y * w + x);
                p[0] = (uint8_t)(17 + 3 * x + 5 * y + 13 * i);
                p[1] = (uint8_t)(83 + 2 * x + 7 * y + 19 * i);
                p[2] = (uint8_t)(203 + 5 * x + y + 23 * i);
                p[3] = (uint8_t)(x ^ y); // Padding is not alpha on a depth-24 visual.
            }
        }
        xcb_void_cookie_t image = xcb_put_image_checked(connection, XCB_IMAGE_FORMAT_Z_PIXMAP,
            window, gc, regions[i].w, regions[i].h, regions[i].x, regions[i].y, 0, 24,
            w * h * 4, pixels);
        if (!checked(connection, image)) return 0;
    }
    return 1;
}

static int geometry_matches(xcb_connection_t *connection, xcb_window_t root,
                            xcb_window_t window, struct geometry frame) {
    xcb_get_geometry_reply_t *reply = xcb_get_geometry_reply(
        connection, xcb_get_geometry(connection, window), NULL);
    int ok = reply && reply->root == root && reply->depth == 24 && !reply->border_width &&
             reply->x == frame.x && reply->y == frame.y && reply->width == frame.w && reply->height == frame.h;
    free(reply);
    return ok;
}

static int complete_exposure(xcb_generic_event_t *event, xcb_window_t window, struct geometry frame) {
    const xcb_expose_event_t *e = (const xcb_expose_event_t *)event;
    return e && e->response_type == XCB_EXPOSE && e->window == window && !e->x && !e->y &&
           e->width == frame.w && e->height == frame.h && !e->count;
}

static int configure(xcb_connection_t *connection, xcb_window_t root, xcb_window_t window,
                     struct geometry old, struct geometry next) {
    uint32_t values[4];
    unsigned count = 0;
    uint16_t mask = 0;
    if (old.x != next.x) { mask |= XCB_CONFIG_WINDOW_X; values[count++] = next.x; }
    if (old.y != next.y) { mask |= XCB_CONFIG_WINDOW_Y; values[count++] = next.y; }
    if (old.w != next.w) { mask |= XCB_CONFIG_WINDOW_WIDTH; values[count++] = next.w; }
    if (old.h != next.h) { mask |= XCB_CONFIG_WINDOW_HEIGHT; values[count++] = next.h; }
    xcb_void_cookie_t request = xcb_configure_window_checked(connection, window, mask, values);
    // GetGeometry fences the change and its notifications before we inspect the event queue.
    if (!geometry_matches(connection, root, window, next) || !checked(connection, request)) return 0;
    xcb_configure_notify_event_t *e = (xcb_configure_notify_event_t *)xcb_poll_for_queued_event(connection);
    int ok = e && e->response_type == XCB_CONFIGURE_NOTIFY && e->sequence == (uint16_t)request.sequence &&
             e->event == window && e->window == window && !e->above_sibling && !e->border_width &&
             !e->override_redirect && e->x == next.x && e->y == next.y &&
             e->width == next.w && e->height == next.h;
    free(e);
    if (ok && (old.w != next.w || old.h != next.h)) {
        xcb_generic_event_t *exposure = xcb_poll_for_queued_event(connection);
        ok = complete_exposure(exposure, window, next) && exposure->sequence == (uint16_t)request.sequence;
        free(exposure);
    }
    return ok;
}

static int invalid_resize(xcb_connection_t *connection, xcb_window_t root, xcb_window_t window) {
    const uint32_t bad[] = {initial.x + 17, 0};
    xcb_void_cookie_t request = xcb_configure_window_checked(
        connection, window, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_WIDTH, bad);
    xcb_generic_error_t *error = xcb_request_check(connection, request);
    int rejected = error && error->error_code == XCB_VALUE && error->major_code == XCB_CONFIGURE_WINDOW &&
                   error->sequence == (uint16_t)request.sequence;
    free(error);
    return rejected && geometry_matches(connection, root, window, initial);
}

static int window_loop(xcb_connection_t *connection, xcb_screen_t *screen) {
    const xcb_window_t window = xcb_generate_id(connection);
    const xcb_gcontext_t gc = xcb_generate_id(connection);
    const uint32_t values[] = {canvas, XCB_EVENT_MASK_EXPOSURE |
        XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE |
        XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
        XCB_EVENT_MASK_BUTTON_1_MOTION};
    const uint32_t foreground = coral;
    xcb_void_cookie_t create = xcb_create_window_checked(
        connection, screen->root_depth, window, screen->root, initial.x, initial.y, initial.w, initial.h, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, values);
    xcb_void_cookie_t graphics = xcb_create_gc_checked(connection, gc, window, XCB_GC_FOREGROUND, &foreground);
    xcb_void_cookie_t map = xcb_map_window_checked(connection, window);
    if (!checked(connection, create) || !checked(connection, graphics) || !checked(connection, map)) return 20;
    enum { created, mapped, red, green, uploaded, relocated, held, dragged, cleared, enlarged, shrunk, chord };
    int stage = created;
    unsigned pressed = 0, step = 0;
    for (;;) {
        xcb_generic_event_t *event = xcb_wait_for_event(connection);
        if (!event) return 21;
        const unsigned type = event->response_type;
        if (type == XCB_MAPPING_NOTIFY) {
            // This client consumes keycodes directly and caches no keymap.
            free(event);
            mark("XCB_MAPPING_NOTIFY");
        } else if (type == XCB_MAP_NOTIFY) {
            const xcb_map_notify_event_t *e = (const xcb_map_notify_event_t *)event;
            int ok = stage == created && e->event == window && e->window == window && !e->override_redirect;
            free(event);
            if (!ok) return 28;
            stage = mapped;
        } else if (type == XCB_EXPOSE) {
            int ok = stage == mapped && complete_exposure(event, window, initial);
            free(event);
            if (!ok || !draw(connection, window, gc, initial, 0)) return 22;
            stage = red;
            mark("MWH_X11_EXPOSE_RED");
        } else if (type == XCB_KEY_PRESS || type == XCB_KEY_RELEASE) {
            const xcb_key_press_event_t *key = (const xcb_key_press_event_t *)event;
            int routed = key->root == screen->root && key->event == window && key->same_screen;
            unsigned detail = key->detail, state = key->state;
            free(event);
            if (!routed) return 23;
            if (stage == shrunk) {
                // Ctrl + Shift + Left, ordered press then reverse release.
                static const struct { uint8_t key; uint16_t before; } sequence[] = {
                    {37, 0}, {50, 4}, {113, 5}, {113, 5}, {50, 5}, {37, 4}
                };
                if (type != (step < 3 ? XCB_KEY_PRESS : XCB_KEY_RELEASE) ||
                    sequence[step].key != detail || sequence[step].before != state) return 37;
                if (++step == sizeof(sequence) / sizeof(sequence[0])) {
                    stage = chord;
                    mark("MWH_X11_CHORD_RELEASED");
                }
                continue;
            }
            if (state) return 38;
            if (type == XCB_KEY_PRESS) {
                if (pressed) return 39;
                pressed = detail;
                continue;
            }
            if (!pressed || pressed != detail) return 40;
            pressed = 0;
            if (detail == 38 && stage == red) {
                if (!draw(connection, window, gc, initial, 1)) return 24;
                stage = green;
                mark("MWH_X11_KEY_A_GREEN");
            } else if (detail == 33 && stage == green) {
                if (!upload(connection, window, gc)) return 27;
                stage = uploaded;
                mark("MWH_X11_PUT_IMAGE");
            } else if (detail == 58 && stage == uploaded) {
                if (!invalid_resize(connection, screen->root, window)) return 29;
                if (!configure(connection, screen->root, window, initial, moved)) return 30;
                stage = relocated;
                mark("MWH_X11_MOVE_PRESERVED");
            } else if (detail == 40 && stage == cleared) {
                if (!draw(connection, window, gc, wide, 1)) return 31;
                stage = enlarged;
                mark("MWH_X11_REDRAW_WIDE");
            } else if (detail == 39 && stage == enlarged) {
                if (!configure(connection, screen->root, window, wide, compact)) return 32;
                if (!draw(connection, window, gc, compact, 1)) return 33;
                stage = shrunk;
                mark("MWH_X11_REDRAW_COMPACT");
            } else if (detail == 24 && stage == chord) {
                break;
            } else return 34;
        } else if (type == XCB_MOTION_NOTIFY) {
            const xcb_motion_notify_event_t *motion = (const xcb_motion_notify_event_t *)event;
            int ok = (stage == held || stage == dragged) && motion->root == screen->root &&
                     motion->event == window && motion->same_screen && motion->state == XCB_BUTTON_MASK_1 &&
                     motion->event_x == motion->root_x - moved.x && motion->event_y == motion->root_y - moved.y;
            if (motion->root_x == 411 && motion->root_y == 350) stage = dragged;
            free(event);
            if (!ok) return 41;
        } else if (type == XCB_BUTTON_PRESS || type == XCB_BUTTON_RELEASE) {
            const xcb_button_press_event_t *button = (const xcb_button_press_event_t *)event;
            int press = type == XCB_BUTTON_PRESS;
            int x = press ? 558 : 411, y = press ? 134 : 350;
            int ok = button->root == screen->root && button->event == window && button->same_screen &&
                     button->detail == 1 && button->state == (press ? 0 : XCB_BUTTON_MASK_1) &&
                     button->root_x == x && button->root_y == y &&
                     button->event_x == x - moved.x && button->event_y == y - moved.y;
            free(event);
            if (!ok || stage != (press ? relocated : dragged)) return 35;
            if (press) {
                stage = held;
                mark("MWH_X11_BUTTON_PRESS");
            } else {
                mark("MWH_X11_DRAG_RELEASE");
                if (!configure(connection, screen->root, window, moved, wide)) return 36;
                stage = cleared;
                mark("MWH_X11_RESIZE_CLEAR");
            }
        } else {
            free(event);
            return 25;
        }
    }
    xcb_void_cookie_t release = xcb_free_gc_checked(connection, gc);
    xcb_void_cookie_t destroy = xcb_destroy_window_checked(connection, window);
    if (!checked(connection, release) || !checked(connection, destroy)) return 26;
    mark("MWH_X11_DESTROYED");
    return 0;
}

static int address_connect(const char *path) {
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    const size_t size = strlen(path) + 1;
    if (size > sizeof(address.sun_path)) return -1;
    memcpy(address.sun_path, path, size);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && connect(fd, (const struct sockaddr *)&address,
                           offsetof(struct sockaddr_un, sun_path) + size)) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static int socket_names(int fd, int pathname) {
    const char path[] = "/tmp/.X11-unix/X0";
    const socklen_t family = offsetof(struct sockaddr_un, sun_path);
    struct sockaddr_un local, peer;
    socklen_t length = sizeof(local);
    memset(&local, 0x5a, sizeof(local));
    if (getsockname(fd, (struct sockaddr *)&local, &length) || length != family ||
        local.sun_family != AF_UNIX || local.sun_path[0] != 0x5a) return 0;
    length = sizeof(peer);
    memset(&peer, 0x5a, sizeof(peer));
    if (getpeername(fd, (struct sockaddr *)&peer, &length) || length != family + sizeof(path) ||
        peer.sun_family != AF_UNIX || peer.sun_path[sizeof(path)] != 0x5a) return 0;
    int abstract = !peer.sun_path[0];
    if ((pathname && abstract) || memcmp(peer.sun_path + abstract, path, sizeof(path) - abstract))
        return 0;
    socklen_t truncated = family + 3;
    memset(&local, 0x5a, sizeof(local));
    if (getpeername(fd, (struct sockaddr *)&local, &truncated) || truncated != length ||
        memcmp(&local, &peer, family + 3) || local.sun_path[3] != 0x5a) return 0;
    if (abstract) mark("MWH_X11_PEER_ABSTRACT");
    else mark("MWH_X11_PEER_PATH");
    return 1;
}

int main(int argc, char **argv) {
    const char *display = getenv("DISPLAY");
    if (argc == 2 && !strcmp(argv[1], "--disabled")) {
        if (display || socket(AF_UNIX, SOCK_STREAM, 0) != -1 || errno != ENOSYS) return 10;
        mark("MWH_X11_DISABLED");
        return 0;
    }
    if (!display || strcmp(display, ":0")) return 11;
    int screen_index = 0;
    xcb_connection_t *connection = NULL;
    if (argc == 1) {
        // The library parses DISPLAY and chooses the local transport itself.
        connection = xcb_connect(NULL, &screen_index);
    } else if (argc == 2 && !strcmp(argv[1], "--path")) {
        if (address_connect("/tmp/.X11-unix/X1") != -1 || errno != ECONNREFUSED) return 12;
        int fd = address_connect("/tmp/.X11-unix/X0");
        if (fd < 0) return 13;
        connection = xcb_connect_to_fd(fd, NULL);
    } else {
        return 14;
    }
    if (!connection || xcb_connection_has_error(connection) || screen_index != 0) return 15;
    if (!socket_names(xcb_get_file_descriptor(connection), argc == 2)) return 18;
    const xcb_setup_t *setup = xcb_get_setup(connection);
    if (!setup || setup->status != 1 || setup->protocol_major_version != 11 ||
        setup->protocol_minor_version || setup->roots_len != 1) return 16;
    xcb_screen_t *screen = xcb_setup_roots_iterator(setup).data;
    if (!screen || screen->width_in_pixels != 800 || screen->height_in_pixels != 600 ||
        screen->root_depth != 24 || !screen->root_visual) return 17;
    int format = 0;
    for (xcb_format_iterator_t it = xcb_setup_pixmap_formats_iterator(setup); it.rem; xcb_format_next(&it))
        if (it.data->depth == 24 && it.data->bits_per_pixel == 32 && it.data->scanline_pad == 32) format = 1;
    if (!format || setup->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST) return 19;
    mark("MWH_X11_XCB_CONNECTED");
    int result = window_loop(connection, screen);
    xcb_disconnect(connection);
    if (!result) mark("MWH_X11_PROBE_PASS");
    return result;
}
