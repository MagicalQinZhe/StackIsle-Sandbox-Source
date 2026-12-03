/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct DshGpuImage DshGpuImage;

/**
 * dsh_gpu_image_load: (skip)
 *
 * Call from a worker. NULL means the caller should use its regular loader.
 */
DshGpuImage *dsh_gpu_image_load(GFile *file, GCancellable *cancel);
void dsh_gpu_image_free(DshGpuImage *image);

/**
 * dsh_gpu_image_texture: (skip)
 *
 * Call on the display's thread. The returned texture owns its DMA-BUF ref.
 */
GdkTexture *dsh_gpu_image_texture(DshGpuImage *image, GdkDisplay *display);

/**
 * dsh_gpu_load_texture_async:
 * @display: the display that will draw the texture
 * @file: a local image
 * @cancel: (nullable): optional cancellation
 * @callback: (scope async) (closure user_data): called when the result is ready
 * @user_data: callback data
 *
 * Loads an image off the UI thread and uses the shared GPU path when available.
 */
void dsh_gpu_load_texture_async(GdkDisplay *display, GFile *file, GCancellable *cancel,
                              GAsyncReadyCallback callback, gpointer user_data);

/**
 * dsh_gpu_load_texture_finish:
 * @result: the asynchronous result
 * @shared: (out): whether the texture uses a shared DMA-BUF
 * @error: error reported by the local image loader
 *
 * Returns: (transfer full): the loaded texture
 */
GdkTexture *dsh_gpu_load_texture_finish(GAsyncResult *result, gboolean *shared, GError **error);

/**
 * dsh_gpu_video_view_new:
 *
 * Creates a video view with a guest OpenGL shader.
 *
 * Returns: (transfer none): the new view
 */
GtkGLArea *dsh_gpu_video_view_new(void);

/**
 * dsh_gpu_video_view_submit:
 * @area: a view from dsh_gpu_video_view_new()
 * @ticket: one-time frame ticket
 * @size: allocation size
 * @width: luma width
 * @height: luma height
 * @depth: 8 for NV12 or 10 for P010
 * @y_pitch: luma row pitch
 * @y_offset: luma offset
 * @uv_pitch: chroma row pitch
 * @uv_offset: chroma offset
 * @matrix: CICP YUV matrix
 * @full_range: whether the image uses full-range levels
 *
 * Imports two read-only planes and schedules a draw on the display thread.
 * The new frame replaces the prior one after a successful import.
 *
 * Returns: whether both planes were imported
 */
gboolean dsh_gpu_video_view_submit(GtkGLArea *area, guint64 ticket, guint size,
    guint width, guint height, guint depth, guint y_pitch, guint y_offset,
    guint uv_pitch, guint uv_offset, guint matrix, gboolean full_range);

G_END_DECLS
