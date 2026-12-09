/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <gio/gio.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

typedef enum {
    DSH_HOST_FAILED,
    DSH_HOST_DISCONNECTED,
    DSH_HOST_BUSY,
    DSH_HOST_DENIED,
    DSH_HOST_FOREGROUND_REQUIRED,
    DSH_HOST_UNAVAILABLE,
    DSH_HOST_UNSUPPORTED,
    DSH_HOST_SESSION_CLOSED,
    DSH_HOST_INVALID_REQUEST,
    DSH_HOST_INVALID_REPLY,
} DshHostError;

#define DSH_HOST_ERROR (dsh_host_error_quark())
GQuark dsh_host_error_quark(void);

/* Arguments may be NULL. They are serialized before returning. The callback
 * runs on the calling thread's main context. Results belong to the caller. */
void dsh_host_call_async(const char *operation, JsonObject *arguments,
                         GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
JsonNode *dsh_host_call_finish(GAsyncResult *result, GError **error);

G_END_DECLS
