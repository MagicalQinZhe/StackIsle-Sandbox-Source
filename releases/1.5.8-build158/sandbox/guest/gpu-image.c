/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "gpu-image.h"
#include "dsh_shared_image.h"

#include <drm_fourcc.h>
#include <virtgpu_drm.h>
#include <xf86drm.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xcb/dri3.h>

struct DshGpuImage {
    int fd;
    unsigned width;
    unsigned height;
};

/* Xorg can give a desktop client the authorized render descriptor even when
 * the render node itself is readable only by root. */
static int open_x11_renderer(void)
{
    int screen = 0;
    xcb_connection_t *connection = xcb_connect(NULL, &screen);
    int fd = -1;
    if (xcb_connection_has_error(connection) == 0) {
        xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(connection));
        while (iterator.rem && screen-- > 0)
            xcb_screen_next(&iterator);
        if (iterator.rem) {
            xcb_dri3_open_reply_t *reply = xcb_dri3_open_reply(connection,
                xcb_dri3_open(connection, iterator.data->root, XCB_NONE), NULL);
            if (reply) {
                int *fds = xcb_dri3_open_reply_fds(connection, reply);
                if (reply->nfd == 1) {
                    fd = fcntl(fds[0], F_DUPFD_CLOEXEC, 0);
                    close(fds[0]);
                } else {
                    for (unsigned i = 0; i < reply->nfd; ++i)
                        close(fds[i]);
                }
                free(reply);
            }
        }
    }
    xcb_disconnect(connection);
    return fd;
}

int dsh_gpu_open_renderer(gboolean needs_venus)
{
    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        fd = open_x11_renderer();
    if (fd < 0)
        return -1;
    drmVersionPtr version = drmGetVersion(fd);
    gboolean supported = version && g_strcmp0(version->name, "virtio_gpu") == 0;
    if (version)
        drmFreeVersion(version);
    uint64_t capsets = 0;
    struct drm_virtgpu_getparam caps = {
        .param = VIRTGPU_PARAM_SUPPORTED_CAPSET_IDs,
        .value = (uintptr_t)&capsets,
    };
    if (!supported || drmIoctl(fd, DRM_IOCTL_VIRTGPU_GETPARAM, &caps) != 0 ||
        !(capsets & (1ULL << VIRTGPU_DRM_CAPSET_VIRGL2)) ||
        (needs_venus && !(capsets & (1ULL << VIRTGPU_DRM_CAPSET_VENUS)))) {
        close(fd);
        return -1;
    }
    const struct drm_virtgpu_context_set_param capset = {
        .param = VIRTGPU_CONTEXT_PARAM_CAPSET_ID,
        .value = VIRTGPU_DRM_CAPSET_VIRGL2,
    };
    struct drm_virtgpu_context_init init = {
        .num_params = 1,
        .ctx_set_params = (uintptr_t)&capset,
    };
    if (drmIoctl(fd, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &init) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int publish(int fd, GBytes *encoded, unsigned width, unsigned height)
{
    const gsize length = g_bytes_get_size(encoded);
    const uint32_t size = dsh_image_blob_size(width, height, length);
    if (!size)
        return -1;
    struct drm_virtgpu_resource_create_blob blob = {
        .blob_mem = VIRTGPU_BLOB_MEM_HOST3D,
        .blob_flags = VIRTGPU_BLOB_FLAG_USE_SHAREABLE | VIRTGPU_BLOB_FLAG_USE_MAPPABLE,
        .size = size,
        .blob_id = DSH_IMAGE_BLOB_TAG | ((uint64_t)width << 16) | height,
    };
    if (drmIoctl(fd, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob) != 0)
        return -1;
    struct drm_virtgpu_map map = {.handle = blob.bo_handle};
    if (drmIoctl(fd, DRM_IOCTL_VIRTGPU_MAP, &map) != 0)
        return -1;
    void *mapping = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map.offset);
    if (mapping == MAP_FAILED)
        return -1;
    uint8_t *status = (uint8_t *)mapping + dsh_image_stride(width) * height;
    memcpy(status + sizeof(uint32_t), g_bytes_get_data(encoded, NULL), length);
    const struct dsh_image_request request = {
        .packet = DSH_IMAGE_MARKER_OPCODE | (4U << 16),
        .marker_length = 12,
        .magic = DSH_IMAGE_COMMAND_MAGIC,
        .resource = blob.res_handle,
        .compressed_length = length,
    };
    struct drm_virtgpu_execbuffer submit = {
        .flags = VIRTGPU_EXECBUF_FENCE_FD_OUT,
        .size = sizeof(request),
        .command = (uintptr_t)&request,
        .bo_handles = (uintptr_t)&blob.bo_handle,
        .num_bo_handles = 1,
        .fence_fd = -1,
    };
    uint32_t ready = 0;
    if (drmIoctl(fd, DRM_IOCTL_VIRTGPU_EXECBUFFER, &submit) == 0 && submit.fence_fd >= 0) {
        struct pollfd completion = {.fd = submit.fence_fd, .events = POLLIN};
        if (poll(&completion, 1, 1500) == 1 && (completion.revents & POLLIN))
            memcpy(&ready, status, sizeof(ready));
        close(submit.fence_fd);
    }
    munmap(mapping, size);
    int dma_buf = -1;
    if (ready == DSH_IMAGE_READY &&
        drmPrimeHandleToFD(fd, blob.bo_handle, DRM_CLOEXEC | DRM_RDWR, &dma_buf) == 0)
        return dma_buf;
    return -1;
}

DshGpuImage *dsh_gpu_image_load(GFile *file, GCancellable *cancel)
{
    int renderer = dsh_gpu_open_renderer(TRUE);
    if (renderer < 0)
        return NULL;
    const int maximum = DSH_IMAGE_MAX_INPUT;
    g_autofree char *path = g_file_get_path(file);
    int width = 0, height = 0;
    int dma_buf = -1;
    GdkPixbufFormat *format = path ? gdk_pixbuf_get_file_info(path, &width, &height) : NULL;
    g_autofree char *name = format ? gdk_pixbuf_format_get_name(format) : NULL;
    if ((g_strcmp0(name, "png") == 0 || g_strcmp0(name, "jpeg") == 0) &&
        dsh_image_blob_size(width, height, 0)) {
        g_autoptr(GFileInputStream) stream = g_file_read(file, cancel, NULL);
        g_autofree void *bytes = g_malloc(maximum + 1);
        gsize count = 0;
        if (stream && g_input_stream_read_all(G_INPUT_STREAM(stream), bytes,
                maximum + 1, &count, cancel, NULL) &&
            count > 0 && count <= (gsize)maximum && !g_cancellable_is_cancelled(cancel)) {
            g_autoptr(GBytes) encoded = g_bytes_new_take(g_steal_pointer(&bytes), count);
            dma_buf = publish(renderer, encoded, width, height);
        }
    }
    close(renderer);
    if (dma_buf < 0)
        return NULL;
    DshGpuImage *image = g_new(DshGpuImage, 1);
    *image = (DshGpuImage){.fd = dma_buf, .width = width, .height = height};
    return image;
}

void dsh_gpu_image_free(DshGpuImage *image)
{
    if (image) {
        close(image->fd);
        g_free(image);
    }
}

static void release_texture(gpointer data)
{
    close(GPOINTER_TO_INT(data));
}

GdkTexture *dsh_gpu_image_texture(DshGpuImage *image, GdkDisplay *display)
{
    g_autoptr(GdkDmabufTextureBuilder) builder = gdk_dmabuf_texture_builder_new();
    int fd = fcntl(image->fd, F_DUPFD_CLOEXEC, 0);
    if (fd < 0)
        return NULL;
    gdk_dmabuf_texture_builder_set_display(builder, display);
    gdk_dmabuf_texture_builder_set_width(builder, image->width);
    gdk_dmabuf_texture_builder_set_height(builder, image->height);
    gdk_dmabuf_texture_builder_set_fourcc(builder, DRM_FORMAT_ABGR8888);
    gdk_dmabuf_texture_builder_set_modifier(builder, DRM_FORMAT_MOD_LINEAR);
    gdk_dmabuf_texture_builder_set_premultiplied(builder, TRUE);
    gdk_dmabuf_texture_builder_set_n_planes(builder, 1);
    gdk_dmabuf_texture_builder_set_fd(builder, 0, fd);
    gdk_dmabuf_texture_builder_set_stride(builder, 0, dsh_image_stride(image->width));
    GdkTexture *texture = gdk_dmabuf_texture_builder_build(builder, release_texture,
        GINT_TO_POINTER(fd), NULL);
    if (!texture)
        close(fd);
    return texture;
}

static void load_regular(GTask *task, gpointer file, gpointer unused, GCancellable *cancel)
{
    (void)unused;
    (void)cancel;
    if (g_task_return_error_if_cancelled(task))
        return;
    GError *error = NULL;
    GdkTexture *texture = gdk_texture_new_from_file(file, &error);
    if (texture)
        g_task_return_pointer(task, texture, g_object_unref);
    else
        g_task_return_error(task, error);
}

static void load_shared(GTask *task, gpointer file, gpointer unused, GCancellable *cancel)
{
    (void)unused;
    g_task_return_pointer(task, dsh_gpu_image_load(file, cancel),
                          (GDestroyNotify)dsh_gpu_image_free);
}

static void shared_ready(GObject *file, GAsyncResult *result, gpointer user_data)
{
    g_autoptr(GTask) task = user_data;
    DshGpuImage *image = g_task_propagate_pointer(G_TASK(result), NULL);
    if (image) {
        GdkTexture *texture = dsh_gpu_image_texture(image, g_task_get_task_data(task));
        dsh_gpu_image_free(image);
        if (texture) {
            g_task_return_pointer(task, texture, g_object_unref);
            return;
        }
    }
    if (!g_task_return_error_if_cancelled(task))
        g_task_run_in_thread(task, load_regular);
    (void)file;
}

void dsh_gpu_load_texture_async(GdkDisplay *display, GFile *file, GCancellable *cancel,
                              GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = g_task_new(file, cancel, callback, user_data);
    g_task_set_task_data(task, g_object_ref(display), g_object_unref);
    g_autoptr(GTask) shared = g_task_new(file, cancel, shared_ready, task);
    g_task_run_in_thread(shared, load_shared);
}

GdkTexture *dsh_gpu_load_texture_finish(GAsyncResult *result, gboolean *shared, GError **error)
{
    GdkTexture *texture = g_task_propagate_pointer(G_TASK(result), error);
    if (shared)
        *shared = GDK_IS_DMABUF_TEXTURE(texture);
    return texture;
}
