/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "host-client.h"

#include <string.h>

#define REQUEST_LIMIT 4096
#define REPLY_LIMIT 65536

G_DEFINE_QUARK (dsh-host-error, dsh_host_error)

static const char *string_member(JsonObject *object, const char *key, const char *fallback) {
    JsonNode *node = json_object_get_member(object, key);
    return node && json_node_get_value_type(node) == G_TYPE_STRING
        ? json_node_get_string(node) : fallback;
}

static int remote_error(const char *code) {
    static const struct { const char *name; DshHostError code; } errors[] = {
        {"host_disconnected", DSH_HOST_DISCONNECTED},
        {"busy", DSH_HOST_BUSY}, {"denied", DSH_HOST_DENIED},
        {"foreground_required", DSH_HOST_FOREGROUND_REQUIRED},
        {"unavailable", DSH_HOST_UNAVAILABLE}, {"unsupported", DSH_HOST_UNSUPPORTED},
        {"media_session", DSH_HOST_SESSION_CLOSED},
        {"motion_session", DSH_HOST_SESSION_CLOSED},
        {"invalid_request", DSH_HOST_INVALID_REQUEST},
    };
    for (guint i = 0; i < G_N_ELEMENTS(errors); i++)
        if (g_str_equal(code, errors[i].name))
            return errors[i].code;
    return DSH_HOST_FAILED;
}

static gboolean accept_reply(GTask *task, const char *contents, gssize length) {
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, contents, length, NULL))
        return FALSE;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root))
        return FALSE;
    JsonObject *reply = json_node_get_object(root);
    JsonNode *ok = json_object_get_member(reply, "ok");
    if (!ok || json_node_get_value_type(ok) != G_TYPE_BOOLEAN)
        return FALSE;
    if (json_node_get_boolean(ok)) {
        JsonNode *result = json_object_get_member(reply, "result");
        if (!result)
            return FALSE;
        g_task_return_pointer(task, json_node_copy(result), (GDestroyNotify)json_node_unref);
        return TRUE;
    }
    JsonNode *failure = json_object_get_member(reply, "error");
    if (!failure || !JSON_NODE_HOLDS_OBJECT(failure))
        return FALSE;
    JsonObject *details = json_node_get_object(failure);
    const char *code = string_member(details, "code", "host_failed");
    const char *message = string_member(details, "message", "Host service failed");
    g_task_return_new_error(task, DSH_HOST_ERROR, remote_error(code), "%s (%s)", message, code);
    return TRUE;
}

static void exchange(GTask *task, gpointer source G_GNUC_UNUSED, gpointer data,
                     GCancellable *cancellable) {
    const char *request = data;
    g_autoptr(GSocketClient) client = g_socket_client_new();
    g_socket_client_set_timeout(client, 70);
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new("/run/dsh-user/host-services.sock");
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocketConnection) connection = g_socket_client_connect(
        client, G_SOCKET_CONNECTABLE(address), cancellable, &error);
    if (connection) {
        GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(connection));
        GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(connection));
        g_autofree char *reply = g_malloc(REPLY_LIMIT);
        if (g_output_stream_write_all(out, request, strlen(request), NULL, cancellable, &error)) {
            gsize used = 0;
            while (used < REPLY_LIMIT) {
                gssize amount = g_input_stream_read(in, reply + used,
                    MIN(4096, REPLY_LIMIT - used), cancellable, &error);
                if (amount <= 0)
                    break;
                const char *newline = memchr(reply + used, '\n', amount);
                if (newline) {
                    if (accept_reply(task, reply, newline - reply))
                        return;
                    break;
                }
                used += amount;
            }
        }
    }
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_task_return_error(task, g_steal_pointer(&error));
    else if (error)
        g_task_return_new_error(task, DSH_HOST_ERROR, DSH_HOST_DISCONNECTED, "%s", error->message);
    else
        g_task_return_new_error(task, DSH_HOST_ERROR, DSH_HOST_INVALID_REPLY,
                                "Host service did not return a valid bounded reply");
}

void dsh_host_call_async(const char *operation, JsonObject *arguments, GCancellable *cancellable,
                         GAsyncReadyCallback callback, gpointer data) {
    g_return_if_fail(operation && *operation);
    g_autoptr(GTask) task = g_task_new(NULL, cancellable, callback, data);
    g_autoptr(JsonObject) object = json_object_new();
    json_object_set_int_member(object, "version", 1);
    json_object_set_string_member(object, "op", operation);
    if (arguments)
        json_object_set_object_member(object, "args", json_object_ref(arguments));
    g_autoptr(JsonNode) root = json_node_new(JSON_NODE_OBJECT);
    json_node_set_object(root, object);
    g_autoptr(JsonGenerator) generator = json_generator_new();
    json_generator_set_root(generator, root);
    gsize length;
    g_autofree char *json = json_generator_to_data(generator, &length);
    if (length >= REQUEST_LIMIT) {
        g_task_return_new_error(task, DSH_HOST_ERROR, DSH_HOST_INVALID_REQUEST,
                                "Host-service request exceeds 4096 bytes");
        return;
    }
    g_task_set_task_data(task, g_strconcat(json, "\n", NULL), g_free);
    g_task_run_in_thread(task, exchange);
}

JsonNode *dsh_host_call_finish(GAsyncResult *result, GError **error) {
    return g_task_propagate_pointer(G_TASK(result), error);
}
