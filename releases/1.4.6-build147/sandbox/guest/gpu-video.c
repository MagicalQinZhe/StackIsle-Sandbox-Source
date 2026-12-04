/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gpu-image.h"

#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <drm_fourcc.h>
#include <fcntl.h>
#include <stdint.h>
#include <virtgpu_drm.h>
#include <xf86drm.h>
#include <unistd.h>

int dsh_gpu_open_renderer(gboolean needs_venus);

typedef struct {
    GLuint program, vao, planes[2];
    GLint luma_location, chroma_location, levels_location, weights_location;
    int renderer;
    float y_bias, uv_bias, y_scale, uv_scale, kr, kb;
} VideoView;

static const char vertex[] =
    "out vec2 uv;\n"
    "void main() {\n"
    "  vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
    "  uv = vec2(corner.x, 1.0 - corner.y);\n"
    "  gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char fragment[] =
    "in vec2 uv;\n"
    "out vec4 color;\n"
    "uniform sampler2D luma, chroma;\n"
    "uniform vec4 levels;\n"
    "uniform vec2 weights;\n"
    "void main() {\n"
    "  float y = (texture(luma, uv).r - levels.x) * levels.z;\n"
    "  vec2 cbcr = (texture(chroma, uv).rg - levels.y) * levels.w;\n"
    "  float r = y + 2.0 * (1.0 - weights.x) * cbcr.y;\n"
    "  float b = y + 2.0 * (1.0 - weights.y) * cbcr.x;\n"
    "  float g = (y - weights.x * r - weights.y * b) / (1.0 - weights.x - weights.y);\n"
    "  color = vec4(clamp(vec3(r,g,b), 0.0, 1.0), 1.0);\n"
    "}\n";

static GLuint shader(GLenum stage, const char *source)
{
    GLuint id = glCreateShader(stage);
    const char *header = epoxy_is_desktop_gl()
        ? "#version 130\n"
        : "#version 300 es\nprecision highp float;\n";
    const char *parts[] = {header, source};
    glShaderSource(id, G_N_ELEMENTS(parts), parts, NULL);
    glCompileShader(id);
    GLint ready = GL_FALSE;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ready);
    if (ready)
        return id;
    glDeleteShader(id);
    return 0;
}

static gboolean init_program(VideoView *view)
{
    GLuint shaders[] = {shader(GL_VERTEX_SHADER, vertex), shader(GL_FRAGMENT_SHADER, fragment)};
    GLint linked = GL_FALSE;
    if (shaders[0] && shaders[1]) {
        view->program = glCreateProgram();
        glAttachShader(view->program, shaders[0]);
        glAttachShader(view->program, shaders[1]);
        glLinkProgram(view->program);
        glGetProgramiv(view->program, GL_LINK_STATUS, &linked);
        if (linked) {
            glGenVertexArrays(1, &view->vao);
            view->luma_location = glGetUniformLocation(view->program, "luma");
            view->chroma_location = glGetUniformLocation(view->program, "chroma");
            view->levels_location = glGetUniformLocation(view->program, "levels");
            view->weights_location = glGetUniformLocation(view->program, "weights");
        } else {
            glDeleteProgram(view->program);
            view->program = 0;
        }
    }
    for (guint i = 0; i < G_N_ELEMENTS(shaders); ++i)
        if (shaders[i])
            glDeleteShader(shaders[i]);
    return linked;
}

static void unrealize(GtkGLArea *area, VideoView *view)
{
    gtk_gl_area_make_current(area);
    if (!gtk_gl_area_get_error(area)) {
        glDeleteTextures(2, view->planes);
        glDeleteVertexArrays(1, &view->vao);
        glDeleteProgram(view->program);
    }
    if (view->renderer >= 0)
        close(view->renderer);
    *view = (VideoView){.renderer = -1};
}

static gboolean render(GtkGLArea *area, GdkGLContext *context, VideoView *view)
{
    (void)area;
    (void)context;
    glClearColor(0.05f, 0.08f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!view->planes[0] || !view->program)
        return TRUE;
    glUseProgram(view->program);
    glBindVertexArray(view->vao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, view->planes[0]);
    glUniform1i(view->luma_location, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, view->planes[1]);
    glUniform1i(view->chroma_location, 1);
    glUniform4f(view->levels_location,
        view->y_bias, view->uv_bias, view->y_scale, view->uv_scale);
    glUniform2f(view->weights_location, view->kr, view->kb);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    return TRUE;
}

GtkGLArea *dsh_gpu_video_view_new(void)
{
    GtkGLArea *area = GTK_GL_AREA(gtk_gl_area_new());
    gtk_gl_area_set_required_version(area, 3, 0);
    gtk_gl_area_set_allowed_apis(area, GDK_GL_API_GL | GDK_GL_API_GLES);
    gtk_gl_area_set_auto_render(area, FALSE);
    VideoView *view = g_new0(VideoView, 1);
    view->renderer = -1;
    g_object_set_data_full(G_OBJECT(area), "dsh-video-view", view, g_free);
    g_signal_connect(area, "render", G_CALLBACK(render), view);
    g_signal_connect(area, "unrealize", G_CALLBACK(unrealize), view);
    return area;
}

static GLuint import_plane(EGLDisplay display, int renderer, guint64 ticket, guint size,
    guint width, guint height, guint fourcc, guint pitch, guint offset)
{
    struct drm_virtgpu_resource_create_blob blob = {
        .blob_mem = VIRTGPU_BLOB_MEM_HOST3D,
        .blob_flags = VIRTGPU_BLOB_FLAG_USE_SHAREABLE,
        .size = size,
        .blob_id = ticket,
    };
    if (drmIoctl(renderer, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob) != 0)
        return 0;
    int fd = -1;
    drmPrimeHandleToFD(renderer, blob.bo_handle, DRM_CLOEXEC | DRM_RDWR, &fd);
    struct drm_gem_close gem = {.handle = blob.bo_handle};
    drmIoctl(renderer, DRM_IOCTL_GEM_CLOSE, &gem);
    if (fd < 0)
        return 0;

    const EGLint attrs[] = {EGL_WIDTH, width, EGL_HEIGHT, height,
        EGL_LINUX_DRM_FOURCC_EXT, fourcc, EGL_DMA_BUF_PLANE0_FD_EXT, fd,
        EGL_DMA_BUF_PLANE0_PITCH_EXT, pitch, EGL_DMA_BUF_PLANE0_OFFSET_EXT, offset, EGL_NONE};
    EGLImageKHR image = eglCreateImageKHR(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
    close(fd);
    if (image == EGL_NO_IMAGE_KHR)
        return 0;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    eglDestroyImageKHR(display, image);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &texture);
        return 0;
    }
    return texture;
}

static gboolean fits(guint bytes, guint offset, guint pitch, guint height, guint min_pitch)
{
    return offset < bytes && pitch >= min_pitch && height <= (bytes - offset) / pitch;
}

gboolean dsh_gpu_video_view_submit(GtkGLArea *area, guint64 ticket, guint size,
    guint width, guint height, guint depth, guint y_pitch, guint y_offset,
    guint uv_pitch, guint uv_offset, guint matrix, gboolean full_range)
{
    const gboolean ten = depth == 10;
    const guint sample = ten ? 2 : 1;
    if ((ticket & UINT64_C(0xffff000000000001)) != UINT64_C(0x4456000000000000) ||
        (depth != 8 && !ten) || !width || !height || width > 4096 || height > 4096 ||
        !size || size > 32U * 1024U * 1024U || !gtk_widget_get_realized(GTK_WIDGET(area)))
        return FALSE;
    const guint uv_width = (width + 1) / 2, uv_height = (height + 1) / 2;
    if (!fits(size, y_offset, y_pitch, height, width * sample) ||
        !fits(size, uv_offset, uv_pitch, uv_height, uv_width * sample * 2))
        return FALSE;
    VideoView *view = g_object_get_data(G_OBJECT(area), "dsh-video-view");
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area) || !view)
        return FALSE;
    EGLDisplay display = eglGetCurrentDisplay();
    if (display == EGL_NO_DISPLAY || !epoxy_has_egl_extension(display, "EGL_EXT_image_dma_buf_import") ||
        !epoxy_has_gl_extension("GL_OES_EGL_image") || (!view->program && !init_program(view)))
        return FALSE;
    if (view->renderer < 0)
        view->renderer = dsh_gpu_open_renderer(FALSE);
    if (view->renderer < 0)
        return FALSE;
    GLuint planes[2];
    planes[0] = import_plane(display, view->renderer, ticket, size, width, height,
        ten ? DRM_FORMAT_R16 : DRM_FORMAT_R8, y_pitch, y_offset);
    planes[1] = planes[0] ? import_plane(display, view->renderer, ticket | 1U, size, uv_width, uv_height,
        ten ? DRM_FORMAT_GR1616 : DRM_FORMAT_GR88, uv_pitch, uv_offset) : 0;
    if (!planes[1]) {
        glDeleteTextures(2, planes);
        return FALSE;
    }
    glDeleteTextures(2, view->planes);
    view->planes[0] = planes[0];
    view->planes[1] = planes[1];
    const float storage = ten ? 65535.0f / 64.0f : 255.0f;
    const float shift = ten ? 4.0f : 1.0f;
    view->y_bias = full_range ? 0 : 16 * shift / storage;
    view->uv_bias = 128 * shift / storage;
    view->y_scale = storage / (full_range ? (ten ? 1023 : 255) : 219 * shift);
    view->uv_scale = full_range ? view->y_scale : storage / (224 * shift);
    view->kr = matrix == 9 ? 0.2627f : matrix == 6 || matrix == 5 ? 0.299f : 0.2126f;
    view->kb = matrix == 9 ? 0.0593f : matrix == 6 || matrix == 5 ? 0.114f : 0.0722f;
    gtk_gl_area_queue_render(area);
    return TRUE;
}
