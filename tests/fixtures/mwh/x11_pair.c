// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// One ordinary Ubuntu libxcb connection, two independent top-level windows.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

#define mark(text) ((void)write(STDOUT_FILENO, text "\n", sizeof(text)))
#define stringify_(x) #x
#define stringify(x) stringify_(x)
#define check(test) do { if (!(test)) { mark("MWH_PAIR_FAIL " stringify(__LINE__)); _exit(1); } } while (0)

enum { a = 0, b = 1 };
struct pane {
    int16_t x, y;
    uint16_t w, h;
    const char *title;
    uint32_t color;
    xcb_window_t id;
    xcb_gcontext_t gc;
};
static struct pane windows[2] = {
    {56, 36, 272, 186, "Blue A", 0x236bbb, 0, 0},
    {218, 82, 250, 170, "Orange B", 0xe17e31, 0, 0}
};
static xcb_connection_t *c;
static xcb_window_t root;
static xcb_atom_t progress;
static unsigned mapped, exposed, entered, left, configured, destroyed;

static unsigned bit(xcb_window_t window) {
    check(window == windows[a].id || window == windows[b].id);
    return window == windows[a].id ? 1u : 2u;
}

static void title(struct pane *p) {
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, p->id, XCB_ATOM_WM_NAME,
                        XCB_ATOM_STRING, 8, strlen(p->title), p->title);
}

static void create(struct pane *p, xcb_screen_t *screen) {
    p->id = xcb_generate_id(c);
    p->gc = xcb_generate_id(c);
    const uint32_t attributes[] = {0x142338, XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_EXPOSURE |
        XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS |
        XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_FOCUS_CHANGE};
    xcb_create_window(c, 24, p->id, root, p->x, p->y, p->w, p->h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      screen->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, attributes);
    xcb_create_gc(c, p->gc, p->id, 0, NULL);
    title(p);
    xcb_map_window(c, p->id);
}

static void draw(unsigned index) {
    const struct pane *p = &windows[index];
    const xcb_rectangle_t fills[] = {{12, 12, p->w - 24, p->h - 46},
                                     {12, p->h - 22, p->w - 24, 10}};
    xcb_change_gc(c, p->gc, XCB_GC_FOREGROUND, &p->color);
    xcb_poly_fill_rectangle(c, p->id, p->gc, 2, fills);
    static const unsigned glyph[2][7] = {{14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}};
    xcb_rectangle_t blocks[35];
    unsigned count = 0;
    for (int row = 0; row < 7; ++row)
        for (int col = 0; col < 5; ++col)
            if (glyph[index][row] & (16u >> col))
                blocks[count++] = (xcb_rectangle_t){p->w / 2 - 35 + 14 * col, p->h / 2 - 60 + 14 * row, 14, 14};
    const uint32_t white = 0xf2f6ff;
    xcb_change_gc(c, p->gc, XCB_GC_FOREGROUND, &white);
    xcb_poly_fill_rectangle(c, p->id, p->gc, count, blocks);
}

static void observe(xcb_generic_event_t *event) {
    check(event);
    switch (event->response_type) {
    case XCB_MAP_NOTIFY: mapped |= bit(((xcb_map_notify_event_t *)event)->window); break;
    case XCB_EXPOSE: exposed |= bit(((xcb_expose_event_t *)event)->window); break;
    case XCB_CONFIGURE_NOTIFY: {
        const xcb_configure_notify_event_t *e = (const xcb_configure_notify_event_t *)event;
        const struct pane *p = &windows[bit(e->window) - 1];
        check(e->event == p->id && e->x == p->x && e->y == p->y && e->width == p->w && e->height == p->h);
        configured |= bit(e->window);
        break;
    }
    case XCB_UNMAP_NOTIFY: check(bit(((xcb_unmap_notify_event_t *)event)->window)); break;
    case XCB_DESTROY_NOTIFY: destroyed |= bit(((xcb_destroy_notify_event_t *)event)->window); break;
    case XCB_FOCUS_IN:
    case XCB_FOCUS_OUT: {
        const xcb_focus_in_event_t *e = (const xcb_focus_in_event_t *)event;
        if (e->mode != XCB_NOTIFY_MODE_NORMAL) break;
        if (event->response_type == XCB_FOCUS_IN) entered |= bit(e->event);
        else left |= bit(e->event);
        break;
    }
    case XCB_MAPPING_NOTIFY: break;
    default: check(0); // Includes X errors and input outside its expected phase.
    }
    free(event);
}

static void drain(void) {
    xcb_generic_event_t *event;
    while ((event = xcb_poll_for_queued_event(c))) observe(event);
}

static void verify(const struct pane *p, int alive) {
    xcb_generic_error_t *error = NULL;
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(c, xcb_get_geometry(c, p->id), &error);
    if (alive) {
        check(g && !error && g->root == root && g->depth == 24 && !g->border_width &&
              g->x == p->x && g->y == p->y && g->width == p->w && g->height == p->h);
    } else {
        check(!g && error && error->error_code == XCB_DRAWABLE && error->resource_id == p->id);
    }
    free(g); free(error); error = NULL;
    xcb_get_property_reply_t *name = xcb_get_property_reply(c, xcb_get_property(
        c, 0, p->id, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 0, 32), &error);
    if (alive) {
        check(name && !error && name->type == XCB_ATOM_STRING && name->format == 8 && !name->bytes_after &&
              name->value_len == strlen(p->title) && !memcmp(xcb_get_property_value(name), p->title, name->value_len));
    } else {
        check(!name && error && error->error_code == XCB_WINDOW && error->resource_id == p->id);
    }
    free(name); free(error);
}

static void stage(uint32_t number, unsigned live, unsigned top) {
    for (unsigned i = 0; i < 2; ++i) verify(&windows[i], i < live);
    xcb_query_tree_reply_t *tree = xcb_query_tree_reply(c, xcb_query_tree(c, root), NULL);
    check(tree && tree->root == root && !tree->parent && tree->children_len == live);
    const xcb_window_t *children = xcb_query_tree_children(tree);
    if (live) check(children[live - 1] == windows[top].id);
    if (live == 2) check(children[0] == windows[1 - top].id);
    free(tree);
    xcb_get_input_focus_reply_t *focus = xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
    check(focus && (!live || focus->focus == windows[top].id));
    free(focus);
    drain();
    // Xvfb exposes newly uncovered pixels. A retaining compositor can keep
    // the old surface. Repaint only the requested or damaged windows.
    for (unsigned i = 0; i < live; ++i) if (exposed & (1u << i)) draw(i);
    exposed = configured = entered = left = 0;
    // The reference window manager observes this root property after drawing.
    xcb_void_cookie_t ready = xcb_change_property_checked(
        c, XCB_PROP_MODE_REPLACE, root, progress, XCB_ATOM_CARDINAL, 32, 1, &number);
    check(!xcb_request_check(c, ready) && !xcb_connection_has_error(c));
}

static void input(unsigned index, unsigned key, int x, int y) {
    const struct pane *p = &windows[index];
    for (int released = 0; released <= 1; ) {
        xcb_generic_event_t *event = xcb_wait_for_event(c);
        check(event);
        const unsigned type = key ? XCB_KEY_PRESS : XCB_BUTTON_PRESS;
        if (event->response_type != type + released) {
            observe(event);
            continue;
        }
        const xcb_key_press_event_t *e = (const xcb_key_press_event_t *)event;
        check(e->detail == (key ? key : 1) && e->root == root && e->event == p->id && e->same_screen);
        check(e->state == (!key && released ? XCB_BUTTON_MASK_1 : 0));
        if (!key) check(e->root_x == x && e->root_y == y && e->event_x == x - p->x && e->event_y == y - p->y);
        free(event);
        ++released;
    }
    if (!key) check(entered == (1u << index) && left == (2u >> index));
}

static void move(unsigned index, int x, int y, uint32_t color, const char *name) {
    struct pane *p = &windows[index];
    p->x = x; p->y = y; p->title = name; p->color = color;
    const uint32_t position[] = {x, y};
    xcb_configure_window(c, p->id, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, position);
    title(p);
    check(xcb_flush(c) > 0);
    while (!(configured & (1u << index))) observe(xcb_wait_for_event(c));
    exposed |= 1u << index;
}

static void close_pane(unsigned index) {
    xcb_free_gc(c, windows[index].gc);
    xcb_destroy_window(c, windows[index].id);
    check(xcb_flush(c) > 0);
    while (!(destroyed & (1u << index))) observe(xcb_wait_for_event(c));
}

int main(void) {
    int screen = -1;
    c = xcb_connect(NULL, &screen);
    check(!xcb_connection_has_error(c) && screen == 0);
    xcb_screen_t *display = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    check(display && display->root_depth == 24);
    root = display->root;
    static const char atom[] = "XOS_PAIR_STAGE";
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, sizeof(atom) - 1, atom), NULL);
    check(reply && reply->atom);
    progress = reply->atom;
    free(reply);
    create(&windows[a], display);
    create(&windows[b], display);
    check(xcb_flush(c) > 0);
    while (mapped != 3 || exposed != 3 || !(entered & 2)) observe(xcb_wait_for_event(c));
    stage(1, 2, b); mark("MWH_PAIR_BOTH");
    input(b, 58, 0, 0); move(b, 166, 54, 0x8652bd, "Purple B");
    stage(2, 2, b); mark("MWH_PAIR_B_MOVED");
    input(a, 0, 96, 112);
    stage(3, 2, a); mark("MWH_PAIR_A_RAISED");
    input(a, 38, 0, 0); move(a, 280, 96, 0x179683, "Green A");
    stage(4, 2, a); mark("MWH_PAIR_A_MOVED");
    input(b, 0, 190, 82);
    stage(5, 2, b); mark("MWH_PAIR_B_RAISED");
    input(b, 53, 0, 0); close_pane(b);
    while (!(entered & 1)) observe(xcb_wait_for_event(c));
    stage(6, 1, a); mark("MWH_PAIR_A_ALONE");
    input(a, 40, 0, 0); move(a, 440, 44, 0x2767c9, "Cobalt A");
    stage(7, 1, a); mark("MWH_PAIR_A_FINAL");
    input(a, 24, 0, 0); close_pane(a);
    stage(8, 0, a); mark("MWH_PAIR_CLOSED");
    xcb_disconnect(c);
    return 0;
}
