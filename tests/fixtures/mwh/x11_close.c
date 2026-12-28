// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

#define mark(text) ((void)write(STDOUT_FILENO, text "\n", sizeof(text)))
#define line_(x) #x
#define line(x) line_(x)
#define check(test) do { if (!(test)) { mark("MWH_CLOSE_FAIL " line(__LINE__)); _exit(1); } } while (0)
static xcb_connection_t *c;
static xcb_window_t id;

static xcb_atom_t atom(const char *name) {
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, strlen(name), name), NULL);
    check(r && r->atom);
    xcb_atom_t value = r->atom;
    free(r);
    return value;
}

static void move_to(xcb_window_t window, uint32_t x) {
    check(!xcb_request_check(c, xcb_configure_window_checked(c, window, XCB_CONFIG_WINDOW_X, &x)));
}

static void key_release(xcb_window_t window, uint8_t code) {
    xcb_generic_event_t *event = xcb_wait_for_event(c);
    check(event && event->response_type == XCB_KEY_RELEASE);
    xcb_key_release_event_t *key = (xcb_key_release_event_t *)event;
    check(key->event == window && key->detail == code);
    free(event);
    xcb_get_input_focus_reply_t *focus = xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
    check(focus && focus->focus == window);
    free(focus);
}

int main(void) {
    int screen = -1;
    c = xcb_connect(NULL, &screen);
    check(!xcb_connection_has_error(c) && screen == 0);
    xcb_screen_t *s = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    check(s && s->root_depth == 24);
    // The sibling is deliberately underneath the document. It receives
    // input while the document is minimized and again after its destruction.
    xcb_window_t sibling = xcb_generate_id(c);
    uint32_t base[] = {0x179683, XCB_EVENT_MASK_KEY_RELEASE};
    xcb_create_window(c, 24, sibling, s->root, 120, 48, 280, 160, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      s->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, base);
    check(!xcb_request_check(c, xcb_map_window_checked(c, sibling)));
    id = xcb_generate_id(c);
    uint32_t values[] = {0x236bbb, XCB_EVENT_MASK_KEY_RELEASE};
    xcb_create_window(c, 24, id, s->root, 64, 40, 280, 160, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      s->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, values);
    xcb_atom_t protocols = atom("WM_PROTOCOLS"), remove = atom("WM_DELETE_WINDOW");
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, id, protocols, XCB_ATOM_ATOM, 32, 1, &remove);
    check(!xcb_request_check(c, xcb_map_window_checked(c, id)));
    mark("MWH_CLOSE_READY");
    key_release(id, 58); // M
    move_to(id, 68);
    mark("MWH_CLOSE_MINIMIZE");
    key_release(sibling, 27); // R
    move_to(sibling, 128);
    mark("MWH_CLOSE_RESTORE");
    for (int i = 0; i < 2; ++i) {
        key_release(id, 54); // C
        move_to(id, i ? 100 : 72);
        xcb_generic_event_t *event = xcb_wait_for_event(c);
        check(event && event->response_type == (0x80 | XCB_CLIENT_MESSAGE));
        xcb_client_message_event_t *msg = (xcb_client_message_event_t *)event;
        check(msg->window == id && msg->type == protocols && msg->format == 32);
        check(msg->data.data32[0] == remove && msg->data.data32[1] != 0);
        for (int j = 2; j < 5; ++j) check(!msg->data.data32[j]);
        free(event);
        if (!i) {
            move_to(id, 88);
            mark("MWH_CLOSE_CANCELLED");
        }
    }
    check(!xcb_request_check(c, xcb_destroy_window_checked(c, id)));
    mark("MWH_CLOSE_ACCEPTED");
    key_release(sibling, 24); // Q
    check(!xcb_request_check(c, xcb_destroy_window_checked(c, sibling)));
    mark("MWH_CLOSE_SIBLING_EXIT");
    xcb_disconnect(c);
    return 0;
}
