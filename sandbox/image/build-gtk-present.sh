#!/bin/sh
# Build the GTK4 X11 visual and touch scrolling fixes for the system image.
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: $0 GTK-4.22.4.tar.xz BUILD_DIR IMAGE_ROOT" >&2
    exit 2
fi
archive=$(realpath "$1")
work=$(realpath "$2")
root=$(realpath "$3")
patch_file=$(realpath "$(dirname "$0")/gtk-opaque-x11.patch")
touch_patch=$(realpath "$(dirname "$0")/gtk-touch-kinetic.patch")
version=4.22.4
digest=f474174c27fec97b26809ae28ded2923f37e82fd25783ce31bbee40a99a02e5f9ce517583f0e499d91289e6b0ebae8e2dc249cba721d827ee35c7b867378797d
printf '%s  %s\n' "$digest" "$archive" | sha512sum -c -
cd "$work"
if [ ! -d "gtk-$version" ]; then
    tar -xf "$archive"
fi
cd "gtk-$version"
if ! grep -q 'DSH_GTK_X11_OPAQUE' gdk/gdkdisplay.c; then
    patch -p1 < "$patch_file"
fi
if ! grep -q 'Preserve the kinetic scroll' gtk/gtkscrolledwindow.c; then
    patch -p1 < "$touch_patch"
fi
if [ ! -f output/build.ninja ]; then
    export CFLAGS="-O2 -g1 -fPIC -ffunction-sections -fdata-sections -fstack-protector-strong -fstack-clash-protection"
    export CPPFLAGS="-D_FORTIFY_SOURCE=2"
    export LDFLAGS="-fuse-ld=lld -Wl,--as-needed,-O1,--build-id=sha1,-z,relro,-z,now"
    meson setup output --prefix=/usr --libdir=lib --buildtype=plain \
        -Ddocumentation=false -Dintrospection=enabled -Dbroadway-backend=true \
        -Dprint-cups=enabled -Dman-pages=false -Dbuild-tests=false -Dbuild-testsuite=false
fi
library=gtk/libgtk-4.so.1.2200.4
ninja -C output -j "${DSH_BUILD_JOBS:-4}" "$library"
objcopy --only-keep-debug "output/$library" "$work/gtk-present.debug"
strip --strip-unneeded -o "$work/gtk-present.elf" "output/$library"
sudo install -Dm755 "$work/gtk-present.elf" "$root/usr/lib/${library##*/}"
