// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include <xcb/res.h>
#include <xcb/xcb.h>

static xcb_atom_t named_atom(xcb_connection_t *connection, const char *name)
{
    xcb_intern_atom_reply_t *atom = xcb_intern_atom_reply(connection,
        xcb_intern_atom(connection, 1, strlen(name), name), NULL);
    xcb_atom_t result = atom ? atom->atom : XCB_NONE;
    free(atom);
    return result;
}

static xcb_window_t active_window(xcb_connection_t *connection, xcb_window_t root)
{
    xcb_atom_t atom = named_atom(connection, "_NET_ACTIVE_WINDOW");
    if (!atom) return XCB_NONE;
    xcb_get_property_reply_t *value = xcb_get_property_reply(connection,
        xcb_get_property(connection, 0, root, atom, XCB_ATOM_WINDOW, 0, 1), NULL);
    xcb_window_t window = XCB_NONE;
    if (value && value->format == 32 && value->value_len == 1)
        window = *(const xcb_window_t *)xcb_get_property_value(value);
    free(value);
    return window;
}

static unsigned int client_pid(xcb_connection_t *connection, xcb_window_t window)
{
    const xcb_query_extension_reply_t *extension = xcb_get_extension_data(connection, &xcb_res_id);
    if (!window || !extension || !extension->present)
        return 0;
    const xcb_res_client_id_spec_t spec = {window, XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID};
    xcb_res_query_client_ids_reply_t *reply = xcb_res_query_client_ids_reply(connection,
        xcb_res_query_client_ids(connection, 1, &spec), NULL);
    if (!reply)
        return 0;
    unsigned int pid = 0;
    xcb_res_client_id_value_iterator_t items = xcb_res_query_client_ids_ids_iterator(reply);
    for (; items.rem; xcb_res_client_id_value_next(&items)) {
        if (items.data->spec.mask == XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID &&
            xcb_res_client_id_value_value_length(items.data) > 0) {
            pid = *xcb_res_client_id_value_value(items.data);
            break;
        }
    }
    free(reply);
    return pid;
}

static void print_keyboard_property(xcb_connection_t *connection, xcb_window_t window, const char *property)
{
    xcb_atom_t atom = named_atom(connection, property);
    if (window && atom) {
        xcb_get_property_reply_t *reply = xcb_get_property_reply(connection,
            xcb_get_property(connection, 0, window, atom, XCB_ATOM_STRING, 0, 16), NULL);
        if (reply && reply->type == XCB_ATOM_STRING && reply->format == 8 && !reply->bytes_after) {
            const unsigned char *keys = xcb_get_property_value(reply);
            size_t length = xcb_get_property_value_length(reply);
            size_t i = 0;
            while (i < length && keys[i] >= 32 && keys[i] <= 126)
                ++i;
            if (i == length)
                fwrite(keys, 1, length, stdout);
        }
        free(reply);
    }
    putchar('\n');
}

static int owns_window(xcb_connection_t *connection, xcb_window_t window,
                       const unsigned int *pids, size_t count)
{
    unsigned int owner = client_pid(connection, window);
    for (size_t i = 0; i < count; ++i) {
        if (pids[i] == owner) return 1;
    }
    return 0;
}

static int activate_processes(xcb_connection_t *connection, xcb_window_t root,
                              const unsigned int *pids, size_t count)
{
    if (owns_window(connection, active_window(connection, root), pids, count)) return 0;
    xcb_atom_t stacking = named_atom(connection, "_NET_CLIENT_LIST_STACKING");
    xcb_atom_t activate = named_atom(connection, "_NET_ACTIVE_WINDOW");
    if (!stacking || !activate) return 1;
    xcb_get_property_reply_t *value = xcb_get_property_reply(connection,
        xcb_get_property(connection, 0, root, stacking, XCB_ATOM_WINDOW, 0, 4096), NULL);
    if (!value) return 1;
    xcb_window_t target = XCB_NONE;
    if (value->format == 32) {
        const xcb_window_t *windows = xcb_get_property_value(value);
        for (uint32_t i = value->value_len; i > 0; --i) {
            if (owns_window(connection, windows[i - 1], pids, count)) {
                target = windows[i - 1];
                break;
            }
        }
    }
    free(value);
    if (!target) return 1;
    xcb_client_message_event_t event = {
        .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = target,
        .type = activate, .data.data32 = {2, XCB_CURRENT_TIME},
    };
    const uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
    xcb_generic_error_t *error = xcb_request_check(connection,
        xcb_send_event_checked(connection, 0, root, mask, (const char *)&event));
    int status = error != NULL;
    free(error);
    return status;
}

int main(int argc, char **argv)
{
    int keyboard = argc == 2 && strcmp(argv[1], "--keyboard-accessory") == 0;
    size_t count = 0;
    unsigned int *pids = NULL;
    if (argc != 1 && !keyboard) {
        if (argc < 3 || strcmp(argv[1], "--activate-pid")) return 2;
        count = (size_t)(argc - 2);
        pids = calloc(count, sizeof(*pids));
        if (!pids) return 1;
        for (size_t i = 0; i < count; ++i) {
            char *end;
            unsigned long pid = strtoul(argv[i + 2], &end, 10);
            if (!pid || pid > UINT_MAX || *end) {
                free(pids);
                return 2;
            }
            pids[i] = (unsigned int)pid;
        }
    }
    int screen_index;
    xcb_connection_t *connection = xcb_connect(NULL, &screen_index);
    if (xcb_connection_has_error(connection)) {
        free(pids);
        xcb_disconnect(connection);
        return 1;
    }
    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(connection));
    for (; screen_index > 0 && screens.rem; --screen_index)
        xcb_screen_next(&screens);
    if (!screens.rem) {
        free(pids);
        xcb_disconnect(connection);
        return 1;
    }
    xcb_window_t root = screens.data->root;
    if (pids) {
        int status = activate_processes(connection, root, pids, count);
        free(pids);
        xcb_disconnect(connection);
        return status;
    }
    xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(connection,
        xcb_get_geometry(connection, root), NULL);
    if (!geometry) {
        xcb_disconnect(connection);
        return 1;
    }
    xcb_window_t window = active_window(connection, root);
    printf("%u %u %u %u\n", geometry->width, geometry->height, window,
           client_pid(connection, window));
    if (keyboard) {
        print_keyboard_property(connection, window, "_DSH_KEYBOARD_ACCESSORY_V1");
        print_keyboard_property(connection, window, "_DSH_KEYBOARD_LAYOUT_V1");
    }
    free(geometry);
    xcb_disconnect(connection);
    return 0;
}
