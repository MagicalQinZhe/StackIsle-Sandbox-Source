#!/bin/sh
set -eu

source=$1
prefix=$2
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"

cc -O2 -Wall -Wextra -Werror -fPIC -shared -Wl,-soname,libdsh-gpu-image.so.1 \
    $(pkg-config --cflags gtk4 libdrm xcb-dri3 epoxy) "$source/gpu-image.c" "$source/gpu-video.c" \
    -o libdsh-gpu-image.so.1 $(pkg-config --libs gtk4 libdrm xcb-dri3 epoxy)
ln -s libdsh-gpu-image.so.1 libdsh-gpu-image.so
g-ir-scanner --quiet --warn-all --namespace=DshGpu --nsversion=1.0 \
    --identifier-prefix=DshGpu --symbol-prefix=dsh_gpu --include=Gtk-4.0 \
    --pkg=gtk4 --library=dsh-gpu-image -L . -I "$source" \
    "$source/gpu-image.h" "$source/gpu-image.c" "$source/gpu-video.c" -o DshGpu-1.0.gir \
    $(pkg-config --cflags libdrm xcb-dri3 epoxy)
g-ir-compiler DshGpu-1.0.gir -o DshGpu-1.0.typelib

install -Dm755 libdsh-gpu-image.so.1 "$prefix/usr/local/lib/libdsh-gpu-image.so.1"
ln -sfn libdsh-gpu-image.so.1 "$prefix/usr/local/lib/libdsh-gpu-image.so"
install -Dm644 "$source/gpu-image.h" "$prefix/usr/local/include/dsh-gpu-image.h"
install -Dm644 DshGpu-1.0.typelib "$prefix/usr/lib/girepository-1.0/DshGpu-1.0.typelib"
install -Dm644 DshGpu-1.0.gir "$prefix/usr/local/share/gir-1.0/DshGpu-1.0.gir"
mkdir -p "$prefix/usr/local/lib/pkgconfig"
cat > "$prefix/usr/local/lib/pkgconfig/dsh-gpu-image.pc" <<'PC'
prefix=/usr/local
libdir=${prefix}/lib
includedir=${prefix}/include

Name: DSH GPU Image
Description: Shared image and video textures for DSH GTK4 apps
Version: 1.0
Requires: gtk4
Libs: -L${libdir} -ldsh-gpu-image
Cflags: -I${includedir}
PC
