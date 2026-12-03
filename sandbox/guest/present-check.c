/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <xcb/present.h>
#include <xcb/xcb.h>

static int64_t milliseconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * INT64_C(1000) + now.tv_nsec / 1000000;
}

static unsigned long number(const char *text, unsigned long maximum)
{
    char *end;
    errno = 0;
    unsigned long value = strtoul(text, &end, 0);
    if (errno || !*text || *end || value == 0 || value > maximum)
        return 0;
    return value;
}

int main(int argc, char **argv)
{
    unsigned long window = argc >= 2 ? number(argv[1], UINT32_MAX) : 0;
    unsigned long duration = argc == 3 ? number(argv[2], 60) : 5;
    if (argc > 3 || !window || !duration) {
        fputs("Usage: dsh-present-check WINDOW_ID [SECONDS]\n", stderr);
        return 2;
    }

    xcb_connection_t *connection = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(connection)) {
        fputs("Cannot open X11 display.\n", stderr);
        xcb_disconnect(connection);
        return 1;
    }
    const xcb_query_extension_reply_t *present = xcb_get_extension_data(connection, &xcb_present_id);
    if (!present || !present->present) {
        fputs("X11 Present is unavailable.\n", stderr);
        xcb_disconnect(connection);
        return 1;
    }
    xcb_present_event_t event_id = xcb_generate_id(connection);
    xcb_generic_error_t *error = xcb_request_check(connection,
        xcb_present_select_input_checked(connection, event_id, (xcb_window_t)window,
                                         XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY));
    if (error) {
        fprintf(stderr, "Cannot observe X11 window %lu (X11 error %u).\n", window, error->error_code);
        free(error);
        xcb_disconnect(connection);
        return 1;
    }

    xcb_get_geometry_reply_t *size = xcb_get_geometry_reply(connection,
        xcb_get_geometry(connection, window), NULL);
    xcb_get_geometry_reply_t *root = size ? xcb_get_geometry_reply(connection,
        xcb_get_geometry(connection, size->root), NULL) : NULL;
    unsigned int copies = 0, flips = 0, skips = 0, suboptimal = 0, other = 0;
    struct pollfd watch = {.fd = xcb_get_file_descriptor(connection), .events = POLLIN};
    int64_t deadline = milliseconds() + (int64_t)duration * 1000;
    while (milliseconds() < deadline) {
        xcb_generic_event_t *event = xcb_poll_for_event(connection);
        if (!event) {
            int64_t remaining = deadline - milliseconds();
            if (remaining <= 0 || xcb_connection_has_error(connection))
                break;
            if (poll(&watch, 1, (int)remaining) < 0 && errno != EINTR)
                break;
            continue;
        }
        if ((event->response_type & 0x7f) == XCB_GE_GENERIC) {
            const xcb_ge_generic_event_t *generic = (const xcb_ge_generic_event_t *)event;
            if (generic->extension == present->major_opcode &&
                generic->event_type == XCB_PRESENT_COMPLETE_NOTIFY) {
                const xcb_present_complete_notify_event_t *complete =
                    (const xcb_present_complete_notify_event_t *)event;
                if (complete->event == event_id && complete->kind == XCB_PRESENT_COMPLETE_KIND_PIXMAP) {
                    switch (complete->mode) {
                    case XCB_PRESENT_COMPLETE_MODE_COPY: ++copies; break;
                    case XCB_PRESENT_COMPLETE_MODE_FLIP: ++flips; break;
                    case XCB_PRESENT_COMPLETE_MODE_SKIP: ++skips; break;
                    case XCB_PRESENT_COMPLETE_MODE_SUBOPTIMAL_COPY: ++suboptimal; break;
                    default: ++other; break;
                    }
                }
            }
        }
        free(event);
    }
    printf("{\"window\":%lu,\"copy\":%u,\"flip\":%u,\"skip\":%u,\"suboptimal_copy\":%u,\"other\":%u}\n",
           window, copies, flips, skips, suboptimal, other);
    if (size && root)
        fprintf(stderr, "window=%ux%u depth=%u root=%ux%u depth=%u\n",
                size->width, size->height, size->depth, root->width, root->height, root->depth);
    free(root);
    free(size);
    xcb_disconnect(connection);
    return 0;
}
