/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xlib-xcb.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/shape.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <virtgpu_drm.h>
#include <xcb/dri3.h>
#include <xf86drm.h>

enum { MAX_LAYERS = 8, MARKER = 51, MAGIC = 0x4c575344, VERSION = 1 };
#define OVERRIDE "/workspace/.home/.dsh-native-window-layers-off"

struct scene_entry {
    uint32_t resource, x, y, width, height, alpha;
};

struct window_layer {
    Window window;
    Pixmap pixmap;
    Damage damage;
    uint32_t handle;
    bool redirected;
    struct scene_entry entry;
};

struct compositor {
    Display *display;
    xcb_connection_t *connection;
    Window root;
    int node, damage_event;
    struct window_layer layers[MAX_LAYERS];
    unsigned count;
};

static volatile sig_atomic_t running = 1;
static int x_error;

static void stop(int signal_number)
{
    (void)signal_number;
    running = 0;
}

static int capture_error(Display *display, XErrorEvent *event)
{
    (void)display;
    x_error = event->error_code;
    return 0;
}

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static int open_node(const struct compositor *state)
{
    xcb_dri3_open_reply_t *reply = xcb_dri3_open_reply(
        state->connection, xcb_dri3_open(state->connection, state->root, XCB_NONE), NULL);
    if (!reply)
        return -1;
    const unsigned count = reply->nfd;
    int *fds = xcb_dri3_open_reply_fds(state->connection, reply);
    int node = count == 1 ? fds[0] : -1;
    if (count != 1)
        for (unsigned i = 0; i < count; ++i)
            close(fds[i]);
    free(reply);
    if (node < 0)
        return -1;
    drmVersionPtr version = drmGetVersion(node);
    const bool virtio = version && version->name && !strcmp(version->name, "virtio_gpu");
    if (version)
        drmFreeVersion(version);
    if (!virtio) {
        close(node);
        return -1;
    }
    return node;
}

static void release_layer(const struct compositor *state, struct window_layer *layer)
{
    if (layer->handle) {
        struct drm_gem_close request = {.handle = layer->handle};
        drmIoctl(state->node, DRM_IOCTL_GEM_CLOSE, &request);
    }
    if (layer->damage)
        XDamageDestroy(state->display, layer->damage);
    if (layer->pixmap)
        XFreePixmap(state->display, layer->pixmap);
    if (layer->redirected)
        XCompositeUnredirectWindow(state->display, layer->window, CompositeRedirectAutomatic);
    *layer = (struct window_layer){0};
}

static bool export_layer(const struct compositor *state, struct window_layer *layer)
{
    Display *display = state->display;
    XSync(display, False);
    x_error = 0;
    XCompositeRedirectWindow(display, layer->window, CompositeRedirectAutomatic);
    XSync(display, False);
    if (x_error)
        return false;
    layer->redirected = true;
    layer->pixmap = XCompositeNameWindowPixmap(display, layer->window);
    layer->damage = XDamageCreate(display, layer->window, XDamageReportNonEmpty);
    XSync(display, False);
    if (x_error)
        return false;

    xcb_dri3_buffers_from_pixmap_reply_t *reply = xcb_dri3_buffers_from_pixmap_reply(
        state->connection, xcb_dri3_buffers_from_pixmap(state->connection, layer->pixmap), NULL);
    if (!reply)
        return false;
    const unsigned count = reply->nfd;
    int *fds = xcb_dri3_buffers_from_pixmap_reply_fds(state->connection, reply);
    const bool valid = count == 1 && reply->bpp == 32 &&
        reply->width == layer->entry.width && reply->height == layer->entry.height &&
        (reply->depth == 24 || reply->depth == 32);
    const bool imported = valid && drmPrimeFDToHandle(state->node, fds[0], &layer->handle) == 0;
    for (unsigned i = 0; i < count; ++i)
        close(fds[i]);
    free(reply);
    if (!imported)
        return false;
    struct drm_virtgpu_resource_info info = {.bo_handle = layer->handle};
    if (drmIoctl(state->node, DRM_IOCTL_VIRTGPU_RESOURCE_INFO, &info) || !info.res_handle)
        return false;
    layer->entry.resource = info.res_handle;
    return true;
}

static bool full_screen(struct scene_entry entry, const XWindowAttributes *root)
{
    return entry.x == 0 && entry.y == 0 &&
        entry.width == (uint32_t)root->width && entry.height == (uint32_t)root->height;
}

/* Build back to front, starting with a full-screen base. Windows behind it
 * are never redirected and retain the guest's normal resource lifetime. */
static bool collect_layers(struct compositor *state)
{
    Display *display = state->display;
    Window root, parent, *children = NULL;
    unsigned count;
    XWindowAttributes bounds;
    if (!XGetWindowAttributes(display, state->root, &bounds) ||
        !XQueryTree(display, state->root, &root, &parent, &children, &count))
        return false;

    struct window_layer next[MAX_LAYERS] = {0};
    unsigned used = 0;
    bool complete = false;
    while (count) {
        Window window = children[--count];
        XWindowAttributes attributes;
        if (!XGetWindowAttributes(display, window, &attributes))
            break;
        if (attributes.map_state != IsViewable || attributes.class == InputOnly)
            continue;
        const int x = attributes.x, y = attributes.y;
        const int width = attributes.width, height = attributes.height;
        if (x >= bounds.width || y >= bounds.height || x + width <= 0 || y + height <= 0)
            continue;
        if (used == MAX_LAYERS || x < 0 || y < 0 || width > bounds.width - x ||
            height > bounds.height - y || attributes.border_width ||
            (attributes.depth != 24 && attributes.depth != 32))
            break;

        Bool shaped, clip_shaped;
        int bx, by, cx, cy;
        unsigned bw, bh, cw, ch;
        if (!XShapeQueryExtents(display, window, &shaped, &bx, &by, &bw, &bh,
                                &clip_shaped, &cx, &cy, &cw, &ch) || shaped || clip_shaped)
            break;

        struct scene_entry entry = {
            .x = (uint32_t)x, .y = (uint32_t)y, .width = (uint32_t)width,
            .height = (uint32_t)height, .alpha = attributes.depth == 32,
        };
        if (full_screen(entry, &bounds)) {
            // The normal root scanout ignores the alpha channel of the fullscreen base.
            entry.alpha = 0;
            complete = true;
        }
        next[MAX_LAYERS - 1 - used++] = (struct window_layer){.window = window, .entry = entry};
        if (complete)
            break;
    }
    if (children)
        XFree(children);

    /* Unredirected fullscreen content can be flipped straight into the
     * native scanout. Only redirect when a second window needs compositing. */
    if (complete && used > 1) {
        struct window_layer *new_layers = next + (MAX_LAYERS - used);
        for (unsigned i = 0; i < used; ++i) {
            struct window_layer *layer = &new_layers[i];
            for (unsigned j = 0; j < state->count; ++j) {
                struct window_layer *old = &state->layers[j];
                if (old->window != layer->window)
                    continue;
                if (old->entry.width == layer->entry.width &&
                    old->entry.height == layer->entry.height) {
                    layer->entry.resource = old->entry.resource;
                    layer->pixmap = old->pixmap;
                    layer->damage = old->damage;
                    layer->handle = old->handle;
                    layer->redirected = old->redirected;
                    *old = (struct window_layer){0};
                } else {
                    release_layer(state, old);
                }
                break;
            }
            if (!layer->handle && !export_layer(state, layer)) {
                complete = false;
                break;
            }
        }
        if (complete) {
            for (unsigned i = 0; i < state->count; ++i)
                release_layer(state, &state->layers[i]);
            memcpy(state->layers, new_layers, used * sizeof(*new_layers));
            state->count = used;
            return true;
        }
    }

    for (unsigned i = 0; i < MAX_LAYERS; ++i) {
        release_layer(state, &state->layers[i]);
        release_layer(state, &next[i]);
    }
    state->count = 0;
    return false;
}

static int submit_scene(const struct compositor *state, unsigned count, bool changed)
{
    // Standalone Virgl SEND_STRING_MARKER with a versioned, bounded binary payload.
    enum { PREFIX_WORDS = 6, ENTRY_WORDS = 6 };
    _Static_assert(sizeof(struct scene_entry) == ENTRY_WORDS * sizeof(uint32_t), "scene layout");
    uint32_t words[PREFIX_WORDS + MAX_LAYERS * ENTRY_WORDS] = {0};
    uint32_t handles[MAX_LAYERS];
    const uint32_t length = PREFIX_WORDS + count * ENTRY_WORDS;
    words[0] = MARKER | ((length - 1) << 16);
    words[1] = (length - 2) * sizeof(uint32_t);
    words[2] = MAGIC;
    words[3] = VERSION;
    words[4] = count;
    words[5] = changed;
    for (unsigned i = 0; i < count; ++i) {
        const struct window_layer *layer = &state->layers[i];
        if (changed) {
            // XSync flushes the X requests. Wait only for an already-complete
            // producer fence and retry later if the GPU still owns the BO.
            struct drm_virtgpu_3d_wait wait = {
                .handle = layer->handle, .flags = VIRTGPU_WAIT_NOWAIT,
            };
            if (drmIoctl(state->node, DRM_IOCTL_VIRTGPU_WAIT, &wait))
                return errno == EBUSY ? 1 : -1;
        }
        handles[i] = layer->handle;
        memcpy(words + PREFIX_WORDS + i * ENTRY_WORDS, &layer->entry, sizeof(layer->entry));
    }
    struct drm_virtgpu_execbuffer request = {
        .size = length * sizeof(uint32_t), .command = (uintptr_t)words,
        .bo_handles = (uintptr_t)handles, .num_bo_handles = count, .fence_fd = -1,
    };
    return drmIoctl(state->node, DRM_IOCTL_VIRTGPU_EXECBUFFER, &request) ? -1 : 0;
}

static void handle_events(struct compositor *state, bool *topology, bool *dirty)
{
    Display *display = state->display;
    while (XPending(display)) {
        XEvent event;
        XNextEvent(display, &event);
        if (event.type == state->damage_event + XDamageNotify) {
            const XDamageNotifyEvent *damage = (const XDamageNotifyEvent *)&event;
            for (unsigned i = 0; i < state->count; ++i)
                if (damage->damage == state->layers[i].damage) {
                    XDamageSubtract(display, damage->damage, None, None);
                    *dirty = true;
                    break;
                }
        } else if (event.type == ConfigureNotify || event.type == CirculateNotify ||
                   event.type == MapNotify || event.type == UnmapNotify ||
                   event.type == ReparentNotify || event.type == DestroyNotify) {
            *topology = true;
            if (event.type == UnmapNotify || event.type == DestroyNotify)
                for (unsigned i = 0; i < state->count; ++i)
                    if (event.xunmap.window == state->layers[i].window)
                        release_layer(state, &state->layers[i]);
        }
    }
}

int main(void)
{
    struct compositor state = {.display = XOpenDisplay(NULL), .node = -1};
    if (!state.display)
        return 1;
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    XSetErrorHandler(capture_error);
    state.connection = XGetXCBConnection(state.display);
    state.root = DefaultRootWindow(state.display);
    int major = 0, minor = 0, error_base, shape_event;
    if (!XCompositeQueryVersion(state.display, &major, &minor) ||
        (major == 0 && minor < 2) ||
        !XDamageQueryExtension(state.display, &state.damage_event, &error_base) ||
        !XShapeQueryExtension(state.display, &shape_event, &error_base) ||
        (state.node = open_node(&state)) < 0) {
        fputs("X11 window layers: unavailable; keeping the ordinary scanout\n", stderr);
        XCloseDisplay(state.display);
        return 1;
    }

    struct drm_virtgpu_context_set_param param = {
        .param = VIRTGPU_CONTEXT_PARAM_CAPSET_ID, .value = 1, // VIRGL
    };
    struct drm_virtgpu_context_init init = {
        .num_params = 1, .ctx_set_params = (uintptr_t)&param,
    };
    if (drmIoctl(state.node, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &init) ||
        submit_scene(&state, 0, false)) {
        perror("X11 window layers: Virgl context");
        close(state.node);
        XCloseDisplay(state.display);
        return 1;
    }

    XSelectInput(state.display, state.root, SubstructureNotifyMask | StructureNotifyMask);
    XFlush(state.display);
    struct pollfd input = {.fd = ConnectionNumber(state.display), .events = POLLIN};
    bool topology = true, dirty = true, presented = false, disabled = false, announced = false;
    uint64_t sent = 0, scanned = 0, policy_checked = 0;
    while (running) {
        handle_events(&state, &topology, &dirty);
        const uint64_t now = now_ms();
        if (now - policy_checked >= 250) {
            policy_checked = now;
            const bool override = access(OVERRIDE, F_OK) == 0;
            if (disabled != override) {
                disabled = override;
                topology = true;
                fprintf(stderr, "X11 window layers: %s\n", disabled ? "disabled" : "enabled");
            }
        }
        if (topology && now - scanned >= 12) {
            topology = false;
            scanned = now;
            if (disabled) {
                for (unsigned i = 0; i < state.count; ++i)
                    release_layer(&state, &state.layers[i]);
                state.count = 0;
            } else {
                collect_layers(&state);
            }
            dirty = true;
        }
        if (state.count && now - sent >= 16 && (dirty || now - sent >= 200)) {
            if (dirty)
                XSync(state.display, False);
            const int result = submit_scene(&state, state.count, dirty);
            if (result < 0) {
                perror("X11 window layers: submit");
                break;
            }
            if (result == 0) {
                if (!announced) {
                    fprintf(stderr, "X11 window layers: sent %u texture resource IDs\n", state.count);
                    announced = true;
                }
                dirty = false;
                presented = true;
                sent = now;
            }
        } else if (!state.count && presented) {
            submit_scene(&state, 0, false);
            presented = false;
        }
        if (poll(&input, 1, (dirty && state.count) || topology ? 8 : 50) > 0 &&
            (input.revents & (POLLERR | POLLHUP | POLLNVAL)))
            break;
    }
    submit_scene(&state, 0, false);
    for (unsigned i = 0; i < state.count; ++i)
        release_layer(&state, &state.layers[i]);
    close(state.node);
    XCloseDisplay(state.display);
    return 0;
}
