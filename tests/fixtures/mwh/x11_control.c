// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Linux-only reference driver for a private 800x600x24 Xvfb display.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/xtest.h>

struct geometry { int16_t x, y; uint16_t w, h; };

static int capture(xcb_connection_t *connection, xcb_window_t window, struct geometry frame,
                   uint32_t card, const char *name) {
    static unsigned char rgb[800 * 600 * 3];
    const unsigned count = frame.w * frame.h;
    if (!count || frame.w > 800 || frame.h > 600) return 0;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        nanosleep(&(struct timespec){0, 40000000}, NULL);
        xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(
            connection, xcb_get_geometry(connection, window), NULL);
        if (!geometry) return 0;
        int ready = geometry->x == frame.x && geometry->y == frame.y &&
                    geometry->width == frame.w && geometry->height == frame.h &&
                    !geometry->border_width && geometry->depth == 24;
        free(geometry);
        if (!ready) continue;
        xcb_get_image_cookie_t request = xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP,
                                                       window, 0, 0, frame.w, frame.h, 0xffffff);
        xcb_get_image_reply_t *reply = xcb_get_image_reply(connection, request, NULL);
        if (!reply || xcb_get_image_data_length(reply) != (int)count * 4) {
            free(reply);
            return 0;
        }
        const uint8_t *pixels = xcb_get_image_data(reply);
        unsigned fill = 0, canvas = 0, ink = 0;
        for (unsigned i = 0; i < count; ++i) {
            const uint8_t *p = pixels + 4 * i;
            uint32_t value = (p[2] << 16) | (p[1] << 8) | p[0];
            fill += value == card;
            canvas += value == 0x142338;
            ink += value == 0xf2f6ff;
            rgb[3 * i] = p[2];
            rgb[3 * i + 1] = p[1];
            rgb[3 * i + 2] = p[0];
        }
        free(reply);
        unsigned rail = card == 0xf26052 ? 96 : frame.w - 32;
        if (!card) {
            // The last checked PutImage clips seven columns and five rows.
            // Wait for that patch before hashing the complete GetImage reply.
            if (rgb[0] != 79 || rgb[1] != 208 || rgb[2] != 115) continue;
        } else if (card == 0x142338) {
            if (canvas != count) continue;
        } else if (ink != 5328 || fill != (frame.w - 32) * (frame.h - 58) + rail * 10 - ink ||
                   canvas + fill + ink != count) {
            continue;
        }
        FILE *stream = fopen(name, "wbx");
        if (!stream) return 0;
        size_t written = fwrite(rgb, 1, count * 3, stream);
        if (fclose(stream) || written != count * 3) return 0;
        printf("LINUX_FRAME %s %dx%d %ux%u ink=%u card=%u canvas=%u\n", name,
               frame.x, frame.y, frame.w, frame.h, ink, fill, canvas);
        return 1;
    }
    return 0;
}

static void key(xcb_connection_t *connection, uint8_t code) {
    xcb_test_fake_input(connection, XCB_KEY_PRESS, code, 0, XCB_NONE, 0, 0, 0);
    xcb_test_fake_input(connection, XCB_KEY_RELEASE, code, 0, XCB_NONE, 0, 0, 0);
    xcb_flush(connection);
}

static int drive(xcb_connection_t *connection) {
    const struct geometry initial = {96, 88, 320, 200}, moved = {427, 46, 320, 200},
                          wide = {52, 32, 413, 245}, compact = {52, 32, 239, 151};
    for (;;) {
        xcb_generic_event_t *event = xcb_wait_for_event(connection);
        if (!event) return 0;
        if (event->response_type != XCB_MAP_REQUEST) {
            free(event);
            continue;
        }
        xcb_window_t window = ((xcb_map_request_event_t *)event)->window;
        xcb_window_t root = ((xcb_map_request_event_t *)event)->parent;
        free(event);
        // Xvfb has no window manager. Map and assign focus before the
        // application receives Expose and queries the actual focus window.
        xcb_grab_server(connection);
        xcb_map_window(connection, window);
        xcb_set_input_focus(connection, XCB_INPUT_FOCUS_POINTER_ROOT, window, XCB_CURRENT_TIME);
        // From this point the test application owns its ConfigureWindow requests.
        const uint32_t none = 0;
        xcb_change_window_attributes(connection, root, XCB_CW_EVENT_MASK, &none);
        xcb_ungrab_server(connection);
        xcb_flush(connection);
        if (!capture(connection, window, initial, 0xf26052, "red.rgb")) return 0;
        key(connection, 38);
        if (!capture(connection, window, initial, 0x20c798, "green.rgb")) return 0;
        key(connection, 33);
        if (!capture(connection, window, initial, 0, "image.rgb")) return 0;
        key(connection, 58);
        if (!capture(connection, window, moved, 0, "moved.rgb")) return 0;
        xcb_test_fake_input(connection, XCB_MOTION_NOTIFY, 0, 0, root, 558, 134, 0);
        xcb_test_fake_input(connection, XCB_BUTTON_PRESS, 1, 0, XCB_NONE, 0, 0, 0);
        xcb_test_fake_input(connection, XCB_MOTION_NOTIFY, 0, 0, root, 411, 350, 0);
        xcb_test_fake_input(connection, XCB_BUTTON_RELEASE, 1, 0, XCB_NONE, 0, 0, 0);
        xcb_flush(connection);
        if (!capture(connection, window, wide, 0x142338, "cleared.rgb")) return 0;
        key(connection, 40);
        if (!capture(connection, window, wide, 0x20c798, "wide.rgb")) return 0;
        key(connection, 39);
        if (!capture(connection, window, compact, 0x20c798, "compact.rgb")) return 0;
        xcb_test_fake_input(connection, XCB_KEY_PRESS, 37, 0, XCB_NONE, 0, 0, 0);
        xcb_test_fake_input(connection, XCB_KEY_PRESS, 50, 0, XCB_NONE, 0, 0, 0);
        key(connection, 113);
        xcb_test_fake_input(connection, XCB_KEY_RELEASE, 50, 0, XCB_NONE, 0, 0, 0);
        xcb_test_fake_input(connection, XCB_KEY_RELEASE, 37, 0, XCB_NONE, 0, 0, 0);
        key(connection, 24);
        return 1;
    }
}

int main(int argc, char **argv) {
    if (argc < 2 || !getenv("DISPLAY") || strcmp(getenv("DISPLAY"), ":0")) return 1;
    int screen = -1;
    xcb_connection_t *connection = xcb_connect(NULL, &screen);
    if (xcb_connection_has_error(connection) || screen != 0) return 2;
    const xcb_setup_t *setup = xcb_get_setup(connection);
    if (setup->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST) return 3;
    const xcb_screen_t *root = xcb_setup_roots_iterator(setup).data;
    uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
    xcb_void_cookie_t redirect = xcb_change_window_attributes_checked(
        connection, root->root, XCB_CW_EVENT_MASK, &mask);
    if (xcb_request_check(connection, redirect)) return 4;

    // Match MWH's ECONNREFUSED for X1. No listener and no existing file replaced.
    const struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "/tmp/.X11-unix/X1"};
    int unused = -1;
    if (!strcmp(argv[argc - 1], "--path")) {
        unused = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (unused < 0 || bind(unused, (const struct sockaddr *)&addr, sizeof(addr))) return 5;
    }
    pid_t pid = fork();
    if (!pid) {
        execv(argv[1], argv + 1);
        _exit(127);
    }
    int ok = pid > 0 && drive(connection);
    if (pid > 0) {
        if (!ok) kill(pid, SIGTERM);
        int status = 0;
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
            printf("LINUX_PROBE_FAILED status=%d\n", status);
            ok = 0;
        }
    }
    if (unused >= 0) {
        close(unused);
        if (unlink(addr.sun_path)) ok = 0;
    }
    xcb_disconnect(connection);
    if (!ok) return 6;
    puts("LINUX_XCB_CONTROL_PASS");
    return 0;
}
