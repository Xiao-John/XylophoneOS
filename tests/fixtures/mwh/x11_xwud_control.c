// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Xvfb only. Run Ubuntu's xwud unchanged, inspect its real window, and close it.
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/xtest.h>

static int capture(xcb_connection_t *c, xcb_window_t window, int scaled) {
    const unsigned w = scaled ? 400 : 320, h = scaled ? 250 : 200;
    const int x = scaled ? 352 : 40, y = scaled ? 24 : 42;
    xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(c, xcb_get_geometry(c, window), NULL);
    if (!geometry) return 0;
    int valid = geometry->x == x && geometry->y == y && geometry->width == w && geometry->height == h &&
                !geometry->border_width && geometry->depth == 24;
    free(geometry);
    if (!valid) return 0;
    static const char title[] = "xwud: XOS desktop";
    xcb_get_property_cookie_t property = xcb_get_property(
        c, 0, window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 0, sizeof(title));
    xcb_get_property_reply_t *name = xcb_get_property_reply(c, property, NULL);
    if (!name) return 0;
    valid = name->format == 8 && !name->bytes_after &&
            xcb_get_property_value_length(name) == (int)sizeof(title) - 1 &&
            !memcmp(xcb_get_property_value(name), title, sizeof(title) - 1);
    free(name);
    if (!valid) return 0;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        nanosleep(&(struct timespec){0, 40000000}, NULL);
        xcb_get_image_cookie_t request = xcb_get_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, window, 0, 0, w, h, 0xffffff);
        xcb_get_image_reply_t *reply = xcb_get_image_reply(c, request, NULL);
        if (!reply || reply->depth != 24 || xcb_get_image_data_length(reply) != (int)(4 * w * h)) {
            free(reply);
            return 0;
        }
        const unsigned char *pixels = xcb_get_image_data(reply);
        // xwud chooses the first pixel for the initial solid background. Wait
        // for the last row to differ, then let the host check all RGB bytes.
        if (!memcmp(pixels, pixels + 4 * (w * h - 1), 3)) {
            free(reply);
            continue;
        }
        static unsigned char rgb[400 * 250 * 3];
        for (unsigned i = 0; i < w * h; ++i) {
            rgb[3 * i] = pixels[4 * i + 2];
            rgb[3 * i + 1] = pixels[4 * i + 1];
            rgb[3 * i + 2] = pixels[4 * i];
        }
        free(reply);
        FILE *output = fopen("window.rgb", "wbx");
        if (!output) return 0;
        size_t written = fwrite(rgb, 3, w * h, output);
        if (fclose(output) || written != w * h) return 0;
        printf("LINUX_XWUD_FRAME %d %d %u %u %s\n", x, y, w, h, title);
        return 1;
    }
    return 0;
}

static int drive(xcb_connection_t *c, xcb_window_t root, int scaled) {
    xcb_window_t window = XCB_NONE;
    while (window == XCB_NONE) {
        xcb_generic_event_t *event = xcb_wait_for_event(c);
        if (!event) return 0;
        if (event->response_type == XCB_MAP_REQUEST) {
            xcb_map_request_event_t *request = (xcb_map_request_event_t *)event;
            if (request->parent == root) window = request->window;
        }
        free(event);
    }
    xcb_map_window(c, window);
    xcb_set_input_focus(c, XCB_INPUT_FOCUS_POINTER_ROOT, window, XCB_CURRENT_TIME);
    xcb_flush(c);
    if (!capture(c, window, scaled)) return 0;
    if (scaled) {
        xcb_test_fake_input(c, XCB_KEY_PRESS, 24, 0, XCB_NONE, 0, 0, 0);
        xcb_test_fake_input(c, XCB_KEY_RELEASE, 24, 0, XCB_NONE, 0, 0, 0);
    } else {
        xcb_test_fake_input(c, XCB_MOTION_NOTIFY, 0, 0, root, 80, 66, 0);
        xcb_test_fake_input(c, XCB_BUTTON_PRESS, 1, 0, XCB_NONE, 0, 0, 0);
        xcb_test_fake_input(c, XCB_BUTTON_RELEASE, 1, 0, XCB_NONE, 0, 0, 0);
    }
    return xcb_flush(c) > 0;
}

int main(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[1], "normal") && strcmp(argv[1], "scaled"))) return 1;
    int screen = -1, scaled = !strcmp(argv[1], "scaled");
    xcb_connection_t *c = xcb_connect(NULL, &screen);
    if (xcb_connection_has_error(c) || screen != 0) return 2;
    const xcb_setup_t *setup = xcb_get_setup(c);
    if (setup->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST) return 3;
    xcb_window_t root = xcb_setup_roots_iterator(setup).data->root;
    const uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
    xcb_void_cookie_t claim = xcb_change_window_attributes_checked(c, root, XCB_CW_EVENT_MASK, &mask);
    if (xcb_request_check(c, claim)) return 4;
    pid_t pid = fork();
    if (!pid) {
        if (scaled)
            execl("/bin/xwud", "/bin/xwud", "-in", "/view.xwd", "-scale", "-geometry", "400x250+352+24", NULL);
        else
            execl("/bin/xwud", "/bin/xwud", "-in", "/view.xwd", NULL);
        _exit(127);
    }
    if (pid < 0) return 5;
    int ok = drive(c, root, scaled);
    if (!ok) kill(pid, SIGTERM);
    int status = 0;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) ok = 0;
    xcb_disconnect(c);
    if (!ok) return 6;
    puts(scaled ? "LINUX_XWUD_PASS key" : "LINUX_XWUD_PASS click");
    return 0;
}
