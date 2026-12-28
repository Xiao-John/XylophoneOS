// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Xvfb-only window manager and observer. The client runs unmodified in both guests.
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

static xcb_connection_t *c;
static xcb_window_t root, windows[2];
static xcb_atom_t progress;
static const char *const names[] = {"both", "b_moved", "a_raised", "a_moved",
                                    "b_raised", "a_alone", "a_final", "closed"};

static int wait_event(uint8_t type, unsigned i) {
    xcb_generic_event_t *event;
    while ((event = xcb_wait_for_event(c))) {
        int done = 0;
        if (!event->response_type) { free(event); return 0; }
        if (event->response_type == type) {
            if (type == XCB_MAP_REQUEST) {
                const xcb_map_request_event_t *e = (const xcb_map_request_event_t *)event;
                if (e->parent == root) {
                    windows[i] = e->window;
                    done = 1;
                }
            } else {
                const xcb_destroy_notify_event_t *e = (const xcb_destroy_notify_event_t *)event;
                done = e->event == root && e->window == windows[i];
            }
        }
        free(event);
        if (done) return 1;
    }
    return 0;
}

static int ready(unsigned number) {
    for (unsigned n = 0; n < 1000; ++n) {
        xcb_get_property_reply_t *r = xcb_get_property_reply(c, xcb_get_property(
            c, 0, root, progress, XCB_ATOM_CARDINAL, 0, 1), NULL);
        if (!r) return 0;
        unsigned value = 0;
        if (r->format == 32 && r->type == XCB_ATOM_CARDINAL && r->value_len == 1 && !r->bytes_after)
            memcpy(&value, xcb_get_property_value(r), 4);
        free(r);
        if (value >= number) return value == number;
        nanosleep(&(struct timespec){0, 10000000}, NULL);
    }
    return 0;
}

static int inspect(unsigned stage, unsigned index) {
    const int x = index ? (stage == 1 ? 218 : 166) : (stage < 4 ? 56 : stage < 7 ? 280 : 440);
    const int y = index ? (stage == 1 ? 82 : 54) : (stage < 4 ? 36 : stage < 7 ? 96 : 44);
    const char *title = index ? (stage == 1 ? "Orange B" : "Purple B") :
                               (stage < 4 ? "Blue A" : stage < 7 ? "Green A" : "Cobalt A");
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(c, xcb_get_geometry(c, windows[index]), NULL);
    int valid = g && g->root == root && g->x == x && g->y == y && g->depth == 24 && !g->border_width &&
                g->width == (index ? 250 : 272) && g->height == (index ? 170 : 186);
    free(g);
    xcb_get_property_reply_t *name = xcb_get_property_reply(c, xcb_get_property(
        c, 0, windows[index], XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 0, 32), NULL);
    valid = valid && name && name->format == 8 && name->type == XCB_ATOM_STRING && !name->bytes_after &&
            name->value_len == strlen(title) && !memcmp(xcb_get_property_value(name), title, name->value_len);
    free(name);
    return valid;
}

static int capture(unsigned stage) {
    const unsigned live = stage < 6 ? 2 : stage < 8 ? 1 : 0;
    const unsigned top = stage == 1 || stage == 2 || stage == 5;
    xcb_query_tree_reply_t *tree = xcb_query_tree_reply(c, xcb_query_tree(c, root), NULL);
    int valid = tree && tree->children_len == live;
    if (valid && live) valid = xcb_query_tree_children(tree)[live - 1] == windows[top];
    if (valid && live == 2) valid = xcb_query_tree_children(tree)[0] == windows[1 - top];
    free(tree);
    if (!valid) return 0;
    if (live) {
        xcb_get_input_focus_reply_t *focus = xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
        valid = focus && focus->focus == windows[top];
        free(focus);
        if (!valid) return 0;
    }
    for (unsigned i = 0; i < live; ++i) if (!inspect(stage, i)) return 0;
    // Read the visible root composite, including overlap and all vacated areas.
    enum { pixels = 800 * 288 };
    xcb_get_image_reply_t *image = xcb_get_image_reply(c, xcb_get_image(
        c, XCB_IMAGE_FORMAT_Z_PIXMAP, root, 0, 0, 800, 288, 0xffffff), NULL);
    if (!image || image->depth != 24 || xcb_get_image_data_length(image) != 4 * pixels) {
        free(image);
        return 0;
    }
    static uint8_t rgb[3 * pixels];
    const uint8_t *source = xcb_get_image_data(image);
    for (unsigned i = 0; i < pixels; ++i)
        for (unsigned channel = 0; channel < 3; ++channel)
            rgb[3 * i + channel] = source[4 * i + 2 - channel];
    free(image);
    const char *label = names[stage - 1];
    char filename[32];
    snprintf(filename, sizeof(filename), "%s.rgb", label);
    FILE *file = fopen(filename, "wbx");
    if (!file) return 0;
    size_t bytes = fwrite(rgb, 1, sizeof(rgb), file);
    if (fclose(file) || bytes != sizeof(rgb)) return 0;
    printf("LINUX_PAIR_FRAME %s %u %c\n", label, live, !live ? '-' : top ? 'B' : 'A');
    return 1;
}

static void focus(unsigned index) {
    xcb_set_input_focus(c, XCB_INPUT_FOCUS_POINTER_ROOT, windows[index], XCB_CURRENT_TIME);
}

static void key(unsigned code) {
    xcb_test_fake_input(c, XCB_KEY_PRESS, code, 0, XCB_NONE, 0, 0, 0);
    xcb_test_fake_input(c, XCB_KEY_RELEASE, code, 0, XCB_NONE, 0, 0, 0);
}

static void click(unsigned index, int x, int y) {
    const uint32_t above = XCB_STACK_MODE_ABOVE;
    xcb_test_fake_input(c, XCB_MOTION_NOTIFY, 0, 0, root, x, y, 0);
    xcb_configure_window(c, windows[index], XCB_CONFIG_WINDOW_STACK_MODE, &above);
    focus(index);
    xcb_test_fake_input(c, XCB_BUTTON_PRESS, 1, 0, XCB_NONE, 0, 0, 0);
    xcb_test_fake_input(c, XCB_BUTTON_RELEASE, 1, 0, XCB_NONE, 0, 0, 0);
}

static int drive(void) {
    for (unsigned i = 0; i < 2; ++i) {
        if (!wait_event(XCB_MAP_REQUEST, i)) return 0;
        if (i == 1) {
            const uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY;
            xcb_change_window_attributes(c, root, XCB_CW_EVENT_MASK, &mask);
        }
        xcb_map_window(c, windows[i]);
        focus(i);
        if (xcb_flush(c) <= 0) return 0;
    }
    for (unsigned stage = 1; stage <= 8; ++stage) {
        if (!ready(stage) || !capture(stage)) return 0;
        switch (stage) {
        case 1: key(58); break;
        case 2: click(0, 96, 112); break;
        case 3: key(38); break;
        case 4: click(1, 190, 82); break;
        case 5:
            key(53);
            if (xcb_flush(c) <= 0 || !wait_event(XCB_DESTROY_NOTIFY, 1)) return 0;
            focus(0);
            break;
        case 6: key(40); break;
        case 7: key(24); break;
        }
        if (xcb_flush(c) <= 0) return 0;
    }
    return 1;
}

int main(void) {
    int screen = -1;
    c = xcb_connect(NULL, &screen);
    if (xcb_connection_has_error(c) || screen != 0) return 1;
    const xcb_setup_t *setup = xcb_get_setup(c);
    if (setup->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST) return 2;
    root = xcb_setup_roots_iterator(setup).data->root;
    static const char atom[] = "XOS_PAIR_STAGE";
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, sizeof(atom) - 1, atom), NULL);
    if (!reply || !reply->atom) return 3;
    progress = reply->atom;
    free(reply);
    const uint32_t attrs[] = {0x273342, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT};
    xcb_void_cookie_t claim = xcb_change_window_attributes_checked(c, root, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, attrs);
    if (xcb_request_check(c, claim)) return 4;
    xcb_clear_area(c, 0, root, 0, 0, 0, 0);
    if (xcb_flush(c) <= 0) return 5;
    pid_t pid = fork();
    if (!pid) {
        execl("/bin/x11_pair", "/bin/x11_pair", NULL);
        _exit(127);
    }
    if (pid < 0) return 6;
    int ok = drive();
    if (!ok) kill(pid, SIGTERM);
    int status;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) ok = 0;
    xcb_disconnect(c);
    if (!ok) return 7;
    puts("LINUX_PAIR_PASS");
    return 0;
}
