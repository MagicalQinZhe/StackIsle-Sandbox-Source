/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "present_priv.h"
#include "dri3_priv.h"
#include "dsh_window_frame.h"
#include "dixaccess.h"
#include "propertyst.h"

#include <X11/Xatom.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <unistd.h>
#include <virtgpu_drm.h>
#include <xf86drm.h>

enum {
    MaxFrames = 4,
    PendingInterval = 2,
    ReapInterval = 8,
};

struct request {
    present_vblank_ptr vblank;
    uint64_t ust, msc;
};

struct candidate {
    struct request request;
    int producer;
};

struct frame {
    WindowPtr window;
    PixmapPtr pixmap;
    struct present_fence *idle_fence;
    CARD32 serial;
    uint32_t x, y, width, height;
    uint32_t image, resource, status_handle;
    _Atomic uint32_t *status;
    int completed;
};

static struct frame frames[MaxFrames];
static struct frame *visible, *submitted;
static struct candidate oldest, latest;
static struct request awaiting;
static OsTimerPtr reap_timer;
static ScreenPtr active_screen;
static int node = -1;
static Bool clear_pending, trace_enabled, clip_enabled;
static RegionRec published_clip;

static void update_clip(void);

static void close_handle(uint32_t handle)
{
    if (handle) {
        struct drm_gem_close request = { .handle = handle };
        drmIoctl(node, DRM_IOCTL_GEM_CLOSE, &request);
    }
}

static void dispose(struct frame *frame)
{
    if (frame->status)
        munmap(frame->status, DSH_WINDOW_FRAME_STATUS_SIZE);
    if (frame->completed >= 0)
        close(frame->completed);
    close_handle(frame->status_handle);
    close_handle(frame->image);
    *frame = (struct frame){ .completed = -1 };
}

/* A queued frame never blocks the server on a producer or host fence. */
static int poll_fence(int fd)
{
    struct pollfd wait = { .fd = fd, .events = POLLIN };
    if (fd < 0)
        return -1;
    int result = poll(&wait, 1, 0);
    if (result < 0)
        return errno == EINTR ? 0 : -1;
    if (result == 0)
        return 0;
    return (wait.revents & POLLIN) ? 1 : -1;
}

static Bool send_scene(const uint32_t *words, size_t count,
                       const uint32_t *handles, size_t handle_count,
                       int *completion)
{
    struct drm_virtgpu_execbuffer command = {
        .flags = completion ? VIRTGPU_EXECBUF_FENCE_FD_OUT : 0,
        .size = count * sizeof(*words), .command = (uintptr_t) words,
        .bo_handles = (uintptr_t) handles, .num_bo_handles = handle_count,
        .fence_fd = -1,
    };
    if (drmIoctl(node, DRM_IOCTL_VIRTGPU_EXECBUFFER, &command))
        return FALSE;
    if (completion)
        *completion = command.fence_fd;
    return TRUE;
}

static void clear_scene(void)
{
    const uint32_t words[] = { 51 | (5U << 16), 16, 0x4c575344, 1, 0, 0 };
    clear_pending = !send_scene(words, ARRAY_SIZE(words), NULL, 0, NULL);
    visible = NULL;
}

_X_EXPORT Bool present_dsh_needs_flush(ScreenPtr screen)
{
    return clear_pending && active_screen == screen;
}

_X_EXPORT void present_dsh_flush(ScreenPtr screen)
{
    if (active_screen != screen)
        return;
    if (clear_pending)
        clear_scene();
    else
        update_clip();
}

static uint32_t status(const struct frame *frame)
{
    return atomic_load_explicit(frame->status, memory_order_acquire);
}

static Bool full_clip(WindowPtr window)
{
    if (RegionNumRects(&window->clipList) != 1)
        return FALSE;
    BoxPtr clip = RegionExtents(&window->clipList);
    return clip->x1 == window->drawable.x && clip->y1 == window->drawable.y &&
           clip->x2 == clip->x1 + window->drawable.width &&
           clip->y2 == clip->y1 + window->drawable.height;
}

static Bool viewport(WindowPtr window)
{
    if (!window || !window->viewable || window->borderWidth ||
        window->redirectDraw != RedirectDrawNone || !window->parent ||
        window->parent == window->drawable.pScreen->root)
        return FALSE;
    if (!clip_enabled)
        return full_clip(window);
    ScreenPtr screen = window->drawable.pScreen;
    return window->drawable.x >= 0 && window->drawable.y >= 0 &&
           window->drawable.x + window->drawable.width <= screen->width &&
           window->drawable.y + window->drawable.height <= screen->height &&
           !RegionBroken(&window->clipList) &&
           RegionNumRects(&window->clipList) <= DSH_WINDOW_FRAME_MAX_CLIP_RECTS;
}

static Bool requested(WindowPtr window)
{
    Atom atom = MakeAtom("_DSH_EXPORT_PRESENT", sizeof("_DSH_EXPORT_PRESENT") - 1, FALSE);
    PropertyPtr flag = NULL;
    return atom &&
           dixLookupProperty(&flag, window, atom, serverClient, DixReadAccess) == Success &&
           flag && flag->type == XA_CARDINAL && flag->format == 32 && flag->size == 1 &&
           *(const CARD32 *)flag->data == 1;
}

static void materialize(void)
{
    if (!visible)
        return;
    WindowPtr window = visible->window;
    if (window && window->viewable && window->drawable.width == visible->width &&
        window->drawable.height == visible->height) {
        present_copy_region(&window->drawable, visible->pixmap, NULL, 0, 0);
        present_screen_priv(window->drawable.pScreen)->flush(window);
    }
}

void present_dsh_readback(DrawablePtr drawable)
{
    if (visible && drawable->pScreen == active_screen &&
        drawable == &active_screen->root->drawable)
        materialize();
}

static void complete(struct request request, CARD8 mode)
{
    present_vblank_ptr vblank = request.vblank;
    if (!vblank->crtc || RRCrtcExists(vblank->screen, vblank->crtc))
        (void)present_get_ust_msc(vblank->screen, vblank->crtc, &request.ust, &request.msc);
    present_vblank_notify(vblank, PresentCompleteKindPixmap, mode, request.ust, request.msc);
    present_vblank_destroy(vblank);
}

static struct request dequeue(struct candidate *candidate)
{
    struct request request = candidate->request;
    if (request.vblank)
        close(candidate->producer);
    *candidate = (struct candidate){0};
    return request;
}

static void skip_candidate(struct candidate *candidate)
{
    if (!candidate->request.vblank)
        return;
    struct request request = dequeue(candidate);
    present_vblank_ptr vblank = request.vblank;
    if (trace_enabled)
        ErrorF("DSH_DIRECT_PRESENT skip serial=%u\n", vblank->serial);
    present_pixmap_idle(vblank->pixmap, vblank->window, vblank->serial, vblank->idle_fence);
    complete(request, PresentCompleteModeSkip);
}

static void discard_requests(void)
{
    if (awaiting.vblank) {
        struct request request = awaiting;
        awaiting = (struct request){0};
        /* The submitted buffer stays leased until the host releases it. */
        complete(request, PresentCompleteModeSkip);
    }
    skip_candidate(&oldest);
    skip_candidate(&latest);
}

void present_dsh_scanout_committed(ScreenPtr screen)
{
    if (screen != active_screen ||
        (!visible && !awaiting.vblank && !clear_pending &&
         !oldest.request.vblank && !latest.request.vblank))
        return;

    /* A completed fullscreen KMS flip already supplies the new base. Do not
     * copy the previous window page into it or leave that page above it. */
    discard_requests();
    if (trace_enabled)
        ErrorF("DSH_DIRECT_PRESENT scanout-handoff\n");
    clear_scene();
}

static void fallback(void)
{
    discard_requests();
    if (!visible && !submitted)
        return;

    materialize();
    visible = NULL;
    if (trace_enabled)
        ErrorF("DSH_DIRECT_PRESENT copy-fallback\n");
    /* Drop the leased page only after modesetting has flushed its replacement
     * into the base scanout. Clearing here would expose an older page. */
    clear_pending = TRUE;
}

static Bool matches(const struct frame *frame)
{
    WindowPtr window = frame->window;
    return viewport(window) && requested(window) &&
           window->drawable.x == frame->x && window->drawable.y == frame->y &&
           window->drawable.width == frame->width && window->drawable.height == frame->height;
}

static Bool open_context(ScreenPtr screen)
{
    if (node >= 0)
        return active_screen == screen;
    node = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (node < 0)
        return FALSE;
    const struct drm_virtgpu_context_set_param capset = {
        .param = VIRTGPU_CONTEXT_PARAM_CAPSET_ID, .value = VIRTGPU_DRM_CAPSET_VIRGL2,
    };
    struct drm_virtgpu_context_init init = { .num_params = 1, .ctx_set_params = (uintptr_t) &capset };
    if (drmIoctl(node, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &init)) {
        close(node);
        node = -1;
        return FALSE;
    }
    active_screen = screen;
    const char *trace = getenv("DSH_XORG_DIRECT_PRESENT_TRACE");
    trace_enabled = trace && !strcmp(trace, "1");
    const char *clip = getenv("DSH_XORG_DIRECT_PRESENT_CLIP");
    clip_enabled = clip && !strcmp(clip, "1");
    RegionInit(&published_clip, NULL, 0);
    return TRUE;
}

static int export_pixmap(PixmapPtr pixmap)
{
    int fds[4];
    uint32_t strides[4], offsets[4];
    uint64_t modifier;
    unsigned hint = pixmap->usage_hint;
    pixmap->usage_hint = DSH_PIXMAP_DIRECT_EXPORT;
    int count = dri3_fds_from_pixmap(pixmap, fds, strides, offsets, &modifier);
    pixmap->usage_hint = hint;

    if (count == 1 && !offsets[0])
        return fds[0];
    for (int i = 0; i < count; i++)
        close(fds[i]);
    return -1;
}

static uint32_t create_status(struct frame *frame)
{
    struct drm_virtgpu_resource_create_blob blob = {
        .blob_mem = VIRTGPU_BLOB_MEM_HOST3D, .blob_flags = VIRTGPU_BLOB_FLAG_USE_MAPPABLE,
        .size = DSH_WINDOW_FRAME_STATUS_SIZE, .blob_id = DSH_WINDOW_FRAME_BLOB,
    };
    if (drmIoctl(node, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob))
        return 0;
    frame->status_handle = blob.bo_handle;
    struct drm_virtgpu_map map = { .handle = frame->status_handle };
    if (drmIoctl(node, DRM_IOCTL_VIRTGPU_MAP, &map))
        return 0;
    void *memory = mmap(NULL, DSH_WINDOW_FRAME_STATUS_SIZE, PROT_READ | PROT_WRITE,
                       MAP_SHARED, node, map.offset);
    if (memory == MAP_FAILED)
        return 0;
    frame->status = memory;
    atomic_init(frame->status, DSH_WINDOW_FRAME_PENDING);
    return blob.res_handle;
}

static Bool whole_pixmap(present_vblank_ptr vblank)
{
    RegionPtr valid = vblank->valid;
    if (!valid)
        return TRUE;
    BoxPtr box = RegionExtents(valid);
    return RegionNumRects(valid) == 1 && box->x1 == 0 && box->y1 == 0 &&
           box->x2 == vblank->pixmap->drawable.width &&
           box->y2 == vblank->pixmap->drawable.height;
}

static Bool eligible(present_vblank_ptr vblank)
{
    WindowPtr window = vblank->window;
    PixmapPtr pixmap = vblank->pixmap;
    return viewport(window) && requested(window) &&
           !vblank->x_off && !vblank->y_off && whole_pixmap(vblank) &&
           pixmap->drawable.bitsPerPixel == 32 &&
           pixmap->drawable.width == window->drawable.width &&
           pixmap->drawable.height == window->drawable.height &&
           pixmap->drawable.depth == window->drawable.depth;
}

static Bool tracks(WindowPtr window)
{
    return (visible && visible->window == window) ||
           (awaiting.vblank && awaiting.vblank->window == window) ||
           (oldest.request.vblank && oldest.request.vblank->window == window) ||
           (latest.request.vblank && latest.request.vblank->window == window);
}

static void copy_request(struct request request)
{
    fallback();
    present_copy_vblank(request.vblank);
    complete(request, PresentCompleteModeCopy);
}

static Bool send_page(struct frame *frame, uint32_t status_resource)
{
    WindowPtr window = frame->window;
    ScreenPtr screen = window->drawable.pScreen;
    const uint32_t layers[] = {
        0, 0, 0x4c575344, 2, 2, 1, status_resource,
        0, 0, 0, screen->width, screen->height, 0,
        frame->resource, frame->x, frame->y, frame->width, frame->height, 0,
    };
    uint32_t words[ARRAY_SIZE(layers) + 1 + 4 * DSH_WINDOW_FRAME_MAX_CLIP_RECTS];
    memcpy(words, layers, sizeof(layers));
    size_t length = ARRAY_SIZE(layers);
    if (clip_enabled && (!status_resource || !full_clip(window))) {
        words[3] = DSH_WINDOW_FRAME_CLIPPED_SCENE;
        int count = RegionNumRects(&window->clipList);
        words[length++] = count;
        BoxPtr rects = RegionRects(&window->clipList);
        for (int i = 0; i < count; i++) {
            words[length++] = rects[i].x1;
            words[length++] = rects[i].y1;
            words[length++] = rects[i].x2 - rects[i].x1;
            words[length++] = rects[i].y2 - rects[i].y1;
        }
    }
    words[0] = 51 | ((length - 1) << 16);
    words[1] = (length - 2) * sizeof(words[0]);
    const uint32_t handles[] = {frame->image, frame->status_handle};
    if (clip_enabled && !RegionCopy(&published_clip, &window->clipList))
        return FALSE;
    if (!send_scene(words, length, handles, status_resource ? 2 : 1,
                    status_resource ? &frame->completed : NULL))
        return FALSE;
    if (trace_enabled && !status_resource)
        ErrorF("DSH_DIRECT_PRESENT page-clip serial=%u rects=%d\n",
               frame->serial, RegionNumRects(&window->clipList));
    return TRUE;
}

static void update_clip(void)
{
    if (clip_enabled && visible && !submitted && matches(visible) &&
        !RegionEqual(&published_clip, &visible->window->clipList) &&
        !send_page(visible, 0))
        fallback();
}

static Bool submit_candidate(struct candidate *candidate, struct frame *slot)
{
    if (!candidate->request.vblank)
        return FALSE;
    int ready = poll_fence(candidate->producer);
    if (ready == 0)
        return FALSE;

    struct frame frame = { .completed = -1 };
    if (ready < 0 || drmPrimeFDToHandle(node, candidate->producer, &frame.image) || !frame.image) {
        copy_request(dequeue(candidate));
        return TRUE;
    }
    /* Importing a handle already held on this fd adds no reference. Wait
     * for the older lease before reusing that image. */
    for (unsigned i = 0; i < MaxFrames; i++)
        if (frames[i].image == frame.image)
            return FALSE;

    struct request request = dequeue(candidate);
    present_vblank_ptr vblank = request.vblank;
    WindowPtr window = vblank->window;
    PixmapPtr pixmap = vblank->pixmap;
    struct drm_virtgpu_resource_info info = { .bo_handle = frame.image };
    if (drmIoctl(node, DRM_IOCTL_VIRTGPU_RESOURCE_INFO, &info) || !info.res_handle) {
        dispose(&frame);
        copy_request(request);
        return TRUE;
    }
    frame.window = window;
    frame.pixmap = pixmap;
    frame.resource = info.res_handle;
    frame.serial = vblank->serial;
    frame.x = window->drawable.x;
    frame.y = window->drawable.y;
    frame.width = window->drawable.width;
    frame.height = window->drawable.height;
    uint32_t status_resource = create_status(&frame);
    if (!status_resource || !send_page(&frame, status_resource)) {
        dispose(&frame);
        copy_request(request);
        return TRUE;
    }
    frame.idle_fence = vblank->idle_fence;
    ++pixmap->refcnt;
    vblank->idle_fence = NULL;
    *slot = frame;
    awaiting = request;
    submitted = slot;
    return TRUE;
}

static void acknowledge_frame(void)
{
    struct frame *frame = submitted;
    uint32_t state = status(frame);
    if (state == DSH_WINDOW_FRAME_PENDING) {
        if (poll_fence(frame->completed) <= 0)
            return;
        state = status(frame);
    }
    submitted = NULL;
    struct request request = awaiting;
    awaiting = (struct request){0};
    if (!request.vblank)
        return;

    if (state == DSH_WINDOW_FRAME_ACCEPTED) {
        visible = frame;
        if (trace_enabled)
            ErrorF("DSH_DIRECT_PRESENT flip serial=%u\n", frame->serial);
        complete(request, PresentCompleteModeFlip);
        return;
    }

    if (trace_enabled)
        ErrorF("DSH_DIRECT_PRESENT declined serial=%u state=%u\n", frame->serial, state);
    /* The host did not retain this frame. Return its idle fence to the
     * copy request so the X11 path delivers exactly one idle notification. */
    request.vblank->idle_fence = frame->idle_fence;
    dixDestroyPixmap(frame->pixmap, frame->pixmap->drawable.id);
    dispose(frame);
    copy_request(request);
}

static CARD32 retire_frames(OsTimerPtr timer, CARD32 now, void *argument)
{
    (void)timer;
    (void)now;
    (void)argument;
    if ((visible && !matches(visible)) ||
        (awaiting.vblank && !matches(submitted)))
        fallback();
    if (submitted)
        acknowledge_frame();

    struct frame *slot = NULL;
    Bool busy = FALSE;
    for (unsigned i = 0; i < MaxFrames; i++) {
        struct frame *frame = &frames[i];
        /* Keep the old display reference until the replacement has been
         * acknowledged, even if the host released it in the meantime. */
        if (frame->pixmap && frame != submitted && (!submitted || frame != visible)) {
            uint32_t state = status(frame);
            if (state != DSH_WINDOW_FRAME_ACCEPTED) {
                if (visible == frame) {
                    materialize();
                    visible = NULL;
                }
                present_pixmap_idle(frame->pixmap, frame->window, frame->serial, frame->idle_fence);
                present_fence_destroy(frame->idle_fence);
                if (trace_enabled)
                    ErrorF("DSH_DIRECT_PRESENT idle serial=%u state=%u\n", frame->serial, state);
                dixDestroyPixmap(frame->pixmap, frame->pixmap->drawable.id);
                dispose(frame);
            }
        }
        if (frame->pixmap)
            busy = TRUE;
        else
            slot = frame;
    }

    if (oldest.request.vblank && !eligible(oldest.request.vblank))
        skip_candidate(&oldest);
    if (latest.request.vblank && !eligible(latest.request.vblank))
        skip_candidate(&latest);
    if (!submitted && !clear_pending && slot) {
        if (submit_candidate(&latest, slot))
            skip_candidate(&oldest);
        else
            submit_candidate(&oldest, slot);
    }

    if (oldest.request.vblank || latest.request.vblank || submitted)
        return PendingInterval;
    return busy || clear_pending ? ReapInterval : 0;
}

Bool present_dsh_enqueue(present_vblank_ptr vblank, uint64_t ust, uint64_t msc)
{
    WindowPtr window = vblank->window;
    const char *setting = getenv("DSH_XORG_DIRECT_PRESENT");
    if (!setting || strcmp(setting, "1") || !requested(window) || !open_context(vblank->screen)) {
        if (tracks(window))
            fallback();
        return FALSE;
    }
    if (!eligible(vblank)) {
        if (tracks(window))
            fallback();
        return FALSE;
    }
    if ((visible && (visible->window != window || !matches(visible))) ||
        (awaiting.vblank && (submitted->window != window || !matches(submitted))))
        fallback();
    if (clear_pending)
        return FALSE;

    int fd = export_pixmap(vblank->pixmap);
    if (fd < 0) {
        if (tracks(window))
            fallback();
        return FALSE;
    }
    if (!reap_timer && !(reap_timer = TimerSet(NULL, 0, PendingInterval, retire_frames, NULL))) {
        close(fd);
        if (tracks(window))
            fallback();
        return FALSE;
    }
    /* Keep an older request in flight so continuous slow submissions
     * cannot starve the display. Prefer the newest once its fence is ready. */
    if (!oldest.request.vblank) {
        oldest = latest;
        latest = (struct candidate){0};
    }
    struct candidate *target = oldest.request.vblank ? &latest : &oldest;
    skip_candidate(target);
    *target = (struct candidate){ .request = { vblank, ust, msc }, .producer = fd };
    CARD32 delay = retire_frames(NULL, 0, NULL);
    TimerSet(reap_timer, 0, delay, retire_frames, NULL);
    if (trace_enabled && target->request.vblank)
        ErrorF("DSH_DIRECT_PRESENT defer serial=%u\n", target->request.vblank->serial);
    return TRUE;
}

void present_dsh_forget(WindowPtr window)
{
    Bool tracked = tracks(window);
    for (unsigned i = 0; i < MaxFrames; i++)
        if (frames[i].window == window)
            frames[i].window = NULL;
    if (oldest.request.vblank && oldest.request.vblank->window == window)
        oldest.request.vblank->window = NULL;
    if (latest.request.vblank && latest.request.vblank->window == window)
        latest.request.vblank->window = NULL;
    if (awaiting.vblank && awaiting.vblank->window == window)
        awaiting.vblank->window = NULL;
    if (tracked)
        fallback();
}

void present_dsh_close(ScreenPtr screen)
{
    if (screen != active_screen)
        return;
    TimerFree(reap_timer);
    reap_timer = NULL;
    if (oldest.request.vblank)
        present_vblank_destroy(dequeue(&oldest).vblank);
    if (latest.request.vblank)
        present_vblank_destroy(dequeue(&latest).vblank);
    if (awaiting.vblank)
        present_vblank_destroy(awaiting.vblank);
    awaiting = (struct request){0};
    submitted = NULL;
    clear_scene();
    for (unsigned i = 0; i < MaxFrames; i++) {
        struct frame *frame = &frames[i];
        if (frame->pixmap) {
            present_fence_destroy(frame->idle_fence);
            dixDestroyPixmap(frame->pixmap, frame->pixmap->drawable.id);
            dispose(frame);
        }
    }
    close(node);
    RegionUninit(&published_clip);
    node = -1;
    active_screen = NULL;
    clear_pending = FALSE;
}
