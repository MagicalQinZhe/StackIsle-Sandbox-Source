/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xrender.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { SAMPLE_SIZE = 32 };
static int x_error;

static int handle_x_error(Display *display, XErrorEvent *event)
{
    (void)display;
    x_error = event->error_code;
    return 0;
}

/* Read a small thumbnail of the application's backing pixmap, not the cover. */
static Pixmap visible_frame(Display *display, Window window, Pixmap sample, Picture target,
                            XWindowAttributes *attributes)
{
    if (!XGetWindowAttributes(display, window, attributes) ||
        attributes->map_state != IsViewable || attributes->width < 1 || attributes->height < 1)
        return None;

    XRenderPictFormat *format = XRenderFindVisualFormat(display, attributes->visual);
    if (!format)
        return None;
    x_error = 0;
    Pixmap backing = XCompositeNameWindowPixmap(display, window);
    Picture source = XRenderCreatePicture(display, backing, format, 0, NULL);
    XTransform scale = {{
        {XDoubleToFixed((double)attributes->width / SAMPLE_SIZE), 0, 0},
        {0, XDoubleToFixed((double)attributes->height / SAMPLE_SIZE), 0},
        {0, 0, XDoubleToFixed(1)},
    }};
    XRenderSetPictureTransform(display, source, &scale);
    XRenderComposite(display, PictOpSrc, source, None, target, 0, 0, 0, 0,
                     0, 0, SAMPLE_SIZE, SAMPLE_SIZE);
    XRenderFreePicture(display, source);
    XImage *image = XGetImage(display, sample, 0, 0, SAMPLE_SIZE, SAMPLE_SIZE, AllPlanes, ZPixmap);
    int lit = 0;
    if (image && !x_error) {
        for (int y = 0; y < SAMPLE_SIZE; ++y) {
            for (int x = 0; x < SAMPLE_SIZE; ++x) {
                unsigned long pixel = XGetPixel(image, x, y);
                unsigned long red = (pixel >> 16) & 255, green = (pixel >> 8) & 255, blue = pixel & 255;
                if (red > 12 || green > 12 || blue > 12)
                    ++lit;
            }
        }
    }
    if (image)
        XDestroyImage(image);
    if (lit >= 12)
        return backing;
    XFreePixmap(display, backing);
    return None;
}

int main(int argc, char **argv)
{
    char *end;
    if (argc != 2)
        return 2;
    Window window = strtoul(argv[1], &end, 10);
    if (!window || *end)
        return 2;

    Display *display = XOpenDisplay(NULL);
    if (!display)
        return 1;
    XSetErrorHandler(handle_x_error);
    int major, minor;
    XRenderPictFormat *format = XRenderFindStandardFormat(display, PictStandardARGB32);
    if (!format || !XCompositeQueryVersion(display, &major, &minor) ||
        !XDamageQueryVersion(display, &major, &minor)) {
        XCloseDisplay(display);
        return 1;
    }
    XCompositeRedirectWindow(display, window, CompositeRedirectAutomatic);
    Damage damage = XDamageCreate(display, window, XDamageReportNonEmpty);
    Pixmap sample = XCreatePixmap(display, DefaultRootWindow(display), SAMPLE_SIZE, SAMPLE_SIZE, 32);
    Picture target = XRenderCreatePicture(display, sample, format, 0, NULL);
    XSync(display, False);
    if (x_error) {
        XCloseDisplay(display);
        return 1;
    }

    struct pollfd watches[] = {{STDIN_FILENO, POLLIN, 0}, {ConnectionNumber(display), POLLIN, 0}};
    for (;;) {
        while (XPending(display)) {
            XEvent event;
            XNextEvent(display, &event);
        }
        XDamageSubtract(display, damage, None, None);
        XWindowAttributes attributes;
        Pixmap backing = visible_frame(display, window, sample, target, &attributes);
        if (backing) {
            int x = 0, y = 0;
            Window child;
            XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &x, &y, &child);
            char reply[128];
            int length = snprintf(reply, sizeof(reply), "1 %lu %lu %d %d %d %d\n", backing,
                                  XVisualIDFromVisual(attributes.visual), attributes.width,
                                  attributes.height, x, y);
            if (length > 0 && (size_t)length < sizeof(reply) &&
                write(STDOUT_FILENO, reply, (size_t)length) == length) {
                /* The desktop paints this pixmap until it releases the pipe. */
                while (poll(watches, 1, -1) < 0 && errno == EINTR) {}
            }
            XFreePixmap(display, backing);
            break;
        }
        if (poll(watches, 2, 120) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (watches[0].revents || (watches[1].revents & (POLLERR | POLLHUP)))
            break;
    }
    XCloseDisplay(display);
    return 0;
}
