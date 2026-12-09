#!/bin/sh
# Build the GPL-covered native guest components from the 1.4.6 (147) source release.
set -eu

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 ALPINE_ARM64_ROOT PATCHED_KERNARIUM_CHECKOUT" >&2
    exit 2
fi
root=$(realpath "$1")
kernarium=$(realpath "$2")
image=$(CDPATH= cd "$(dirname "$0")" && pwd)
guest="$image/../guest"
test -r "$root/etc/alpine-release"
test -r "$kernarium/darwin/device/gpu/dsh_shared_image.h"

work=$(sudo mktemp -d "$root/tmp/stackisle-source.XXXXXX")
inside="/tmp/${work##*/}"
group=".stackisle-source-build-${work##*.}"
installed=
cleanup() {
    if [ -n "$installed" ]; then
        sudo apk --root "$root" --no-network del "$group"
    fi
    sudo rm -rf "$work"
}
trap cleanup EXIT

sudo cp "$guest"/*.c "$guest"/*.h "$guest"/ui.css "$guest"/ui.gresource.xml "$work/"
sudo cp "$image"/build-ui.sh "$image"/build-gpu-image.sh "$image"/build-native.sh "$work/"
sudo cp "$kernarium/darwin/device/gpu/dsh_shared_image.h" "$work/"
sudo apk --root "$root" --no-cache add --virtual "$group" \
    build-base gtk+3.0-dev gtk4.0-dev libadwaita-dev gobject-introspection-dev \
    gtksourceview5-dev cmark-dev vte3-dev pcre2-dev libxcomposite-dev libxdamage-dev \
    libxrender-dev libx11-dev libxext-dev libxrandr-dev libxcb-dev libdrm-dev libepoxy-dev json-glib-dev
installed=yes

sudo chroot "$root" sh "$inside/build-ui.sh" "$inside" /
sudo chroot "$root" sh "$inside/build-gpu-image.sh" "$inside" /
sudo chroot "$root" sh "$inside/build-native.sh" "$inside" /
sudo chroot "$root" sh -eu -c '
    cd "$1"
    cc -O2 -Wall -Wextra $(pkg-config --cflags dsh-ui vte-2.91-gtk4 libpcre2-8) \
        console.c -o /usr/local/bin/dsh-console $(pkg-config --libs dsh-ui vte-2.91-gtk4 libpcre2-8)
    cc -O2 -Wall -Wextra $(pkg-config --cflags dsh-ui gtksourceview-5 libcmark) \
        file-preview.c -o /usr/local/bin/dsh-file-preview \
        $(pkg-config --libs dsh-ui gtksourceview-5 libcmark) -ldsh-gpu-image
    cc -O2 -Wall -Wextra -Werror -DDSH_GTK_MODULE -fPIC -shared -Wl,-z,defs \
        $(pkg-config --cflags dsh-ui gtksourceview-5 libcmark) file-preview.c \
        -o /usr/local/lib/dsh-sandbox/gtk-apps/preview.so \
        $(pkg-config --libs dsh-ui gtksourceview-5 libcmark) -ldsh-gpu-image
    cc -O2 -Wall -Wextra app-run.c -o /usr/local/bin/dsh-app-run
    cc -O2 -Wall -Wextra x11-state.c -lxcb -lxcb-res -o /usr/local/bin/dsh-x11-state
    cc -O2 -Wall -Wextra launch-frame.c -lX11 -lXcomposite -lXdamage -lXrender \
        -o /usr/local/bin/dsh-launch-frame
    cc -O2 -Wall -Wextra -Werror $(pkg-config --cflags x11 x11-xcb xcomposite xdamage xext xcb-dri3 libdrm) \
        x11-window-layers.c -o /usr/local/bin/dsh-x11-window-layers \
        $(pkg-config --libs x11 x11-xcb xcomposite xdamage xext xcb-dri3 libdrm)
    cc -O2 -Wall -Wextra -Werror present-check.c -lxcb-present -lxcb -o /usr/local/bin/dsh-present-check
' sh "$inside"
