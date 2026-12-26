#include <xcb/xcb.h>

// Own XdndSelection on a separate connection so requests never get routed
// through SDL's text clipboard or its incoming Xdnd event handler.
enum { AWARE, PROXY, ENTER, POSITION, STATUS, LEAVE, DROP, FINISHED, SELECTION, COPY, TYPES, TARGETS, URI };
static const char *const atoms[] = {"XdndAware",     "XdndProxy",      "XdndEnter",    "XdndPosition",
                                    "XdndStatus",    "XdndLeave",      "XdndDrop",     "XdndFinished",
                                    "XdndSelection", "XdndActionCopy", "XdndTypeList", "TARGETS",
                                    "text/uri-list"};
static struct {
    xcb_connection_t *connection;
    xcb_window_t root, source, target, proxy;
    xcb_atom_t atom[SDL_arraysize(atoms)];
    GBytes *uris;
    bool accepted, waiting, released, dropped;
    Uint64 deadline;
} xdnd;

static void x11_message(int type, uint32_t flags, uint32_t detail, uint32_t action) {
    xcb_client_message_event_t event = {
        .response_type = XCB_CLIENT_MESSAGE,
        .format = 32,
        .window = xdnd.target,
        .type = xdnd.atom[type],
        .data.data32 = {xdnd.source, flags, detail, XCB_CURRENT_TIME, action}};
    xcb_send_event(xdnd.connection, 0, xdnd.proxy, XCB_EVENT_MASK_NO_EVENT, (const char *)&event);
}

static void x11_end(void) {
    if (!xdnd.connection)
        return;
    if (xdnd.target && !xdnd.dropped) {
        x11_message(LEAVE, 0, 0, 0);
        xcb_flush(xdnd.connection);
    }
    xcb_disconnect(xdnd.connection);
    if (xdnd.uris)
        g_bytes_unref(xdnd.uris);
    SDL_zero(xdnd);
}

static uint32_t property(xcb_window_t window, int key) {
    xcb_connection_t *c = xdnd.connection;
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        c, xcb_get_property(c, 0, window, xdnd.atom[key], XCB_GET_PROPERTY_TYPE_ANY, 0, 1), NULL);
    uint32_t value = 0;
    if (reply && reply->format == 32 && reply->value_len)
        memcpy(&value, xcb_get_property_value(reply), sizeof value);
    free(reply);
    return value;
}

static void x11_position(void) {
    xcb_connection_t *c = xdnd.connection;
    xcb_window_t target = XCB_NONE, window = xdnd.root;
    uint32_t version = 0, position = 0;
    // Walk past window-manager decorations to the first aware client.
    for (int depth = 0; window && depth < 32; ++depth) {
        xcb_query_pointer_reply_t *p = xcb_query_pointer_reply(c, xcb_query_pointer(c, window), NULL);
        if (!p)
            break;
        position = ((uint32_t)(uint16_t)p->root_x << 16) | (uint16_t)p->root_y;
        window = p->child;
        free(p);
        if (window && (version = property(window, AWARE)) >= 3) {
            target = window;
            break;
        }
    }
    if (target != xdnd.target) {
        if (xdnd.target)
            x11_message(LEAVE, 0, 0, 0);
        xdnd.target = target;
        xdnd.accepted = xdnd.waiting = false;
        if (target) {
            xcb_window_t proxy = property(target, PROXY);
            xdnd.proxy = proxy && property(proxy, PROXY) == proxy ? proxy : target;
            x11_message(ENTER, SDL_min(version, 5u) << 24, xdnd.atom[URI], 0);
        }
    }
    if (target) {
        x11_message(POSITION, 0, position, xdnd.atom[COPY]);
        xdnd.waiting = true;
    }
    xcb_flush(c);
}

static void x11_respond(const xcb_selection_request_event_t *r) {
    xcb_connection_t *c = xdnd.connection;
    xcb_selection_notify_event_t reply = {.response_type = XCB_SELECTION_NOTIFY,
                                          .time = r->time,
                                          .requestor = r->requestor,
                                          .selection = r->selection,
                                          .target = r->target};
    xcb_atom_t prop = r->property ? r->property : r->target;
    if (r->selection == xdnd.atom[SELECTION] && r->target == xdnd.atom[URI]) {
        size_t size;
        const void *data = g_bytes_get_data(xdnd.uris, &size);
        xcb_change_property(c, XCB_PROP_MODE_REPLACE, r->requestor, prop, r->target, 8, size, data);
        reply.property = prop;
    } else if (r->target == xdnd.atom[TARGETS]) {
        xcb_change_property(c, XCB_PROP_MODE_REPLACE, r->requestor, prop, XCB_ATOM_ATOM, 32, 1,
                            &xdnd.atom[URI]);
        reply.property = prop;
    }
    // XSendEvent always reads a full 32-byte wire event.
    char wire[32] = {0};
    memcpy(wire, &reply, sizeof reply);
    xcb_send_event(c, 0, r->requestor, XCB_EVENT_MASK_NO_EVENT, wire);
    xcb_flush(c);
}

static void x11_poll(const SDL_Event *event) {
    if (xcb_connection_has_error(xdnd.connection) || (xdnd.deadline && SDL_GetTicks() >= xdnd.deadline) ||
        (!xdnd.dropped && event &&
         (event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
          (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_ESCAPE)))) {
        x11_end();
        return;
    }
    xcb_generic_event_t *e;
    while ((e = xcb_poll_for_event(xdnd.connection))) {
        int kind = e->response_type & 0x7f;
        bool end = kind == XCB_SELECTION_CLEAR;
        if (kind == XCB_SELECTION_REQUEST)
            x11_respond((xcb_selection_request_event_t *)e);
        if (kind == XCB_CLIENT_MESSAGE) {
            xcb_client_message_event_t *m = (xcb_client_message_event_t *)e;
            if (m->data.data32[0] == xdnd.target) {
                if (m->type == xdnd.atom[STATUS]) {
                    xdnd.accepted = (m->data.data32[1] & 1) && m->data.data32[4] == xdnd.atom[COPY];
                    xdnd.waiting = false;
                } else if (m->type == xdnd.atom[FINISHED])
                    end = true;
            }
        }
        free(e);
        if (end) {
            x11_end();
            return;
        }
    }
    if (!xdnd.released && event) {
        if (event->type == SDL_EVENT_MOUSE_MOTION)
            x11_position();
        if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT) {
            xdnd.released = true;
            xdnd.deadline = SDL_GetTicks() + 1000;
        }
    }
    if (xdnd.released && !xdnd.dropped && !xdnd.waiting) {
        if (!xdnd.accepted) {
            x11_end();
            return;
        }
        x11_message(DROP, 0, XCB_CURRENT_TIME, 0);
        xcb_flush(xdnd.connection);
        xdnd.dropped = true;
        xdnd.deadline = SDL_GetTicks() + 10000;
    }
}

static bool x11_start(GBytes *uris) {
    x11_end();
    int screen = 0;
    xcb_connection_t *c = xdnd.connection = xcb_connect(NULL, &screen);
    if (xcb_connection_has_error(c))
        goto failed;
    if (g_bytes_get_size(uris) + 32 > 4ull * xcb_get_maximum_request_length(c)) {
        x11_end();
        return SDL_SetError("Selection too large for an X11 drag");
    }
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    while (screen-- && it.rem)
        xcb_screen_next(&it);
    if (!it.rem)
        goto failed;
    xdnd.root = it.data->root;
    xdnd.source = xcb_generate_id(c);
    xcb_create_window(c, XCB_COPY_FROM_PARENT, xdnd.source, xdnd.root, 0, 0, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, NULL);
    xcb_intern_atom_cookie_t cookies[SDL_arraysize(atoms)];
    for (size_t i = 0; i < SDL_arraysize(atoms); ++i)
        cookies[i] = xcb_intern_atom(c, 0, strlen(atoms[i]), atoms[i]);
    for (size_t i = 0; i < SDL_arraysize(atoms); ++i) {
        xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(c, cookies[i], NULL);
        if (!reply)
            goto failed;
        xdnd.atom[i] = reply->atom;
        free(reply);
    }
    xdnd.uris = g_bytes_ref(uris);
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, xdnd.source, xdnd.atom[TYPES], XCB_ATOM_ATOM, 32, 1,
                        &xdnd.atom[URI]);
    xcb_set_selection_owner(c, xdnd.source, xdnd.atom[SELECTION], XCB_CURRENT_TIME);
    x11_position();
    return true;
failed:
    x11_end();
    return SDL_SetError("Cannot start X11 drag");
}
