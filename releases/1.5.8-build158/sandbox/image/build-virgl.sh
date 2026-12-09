#!/bin/sh
set -eu

if [ "$#" -ne 3 ] || [ "$(uname -s):$(uname -m)" != "Linux:aarch64" ]; then
    echo "Usage on ARM64 Alpine: $0 MESA-26.1.6.tar.xz BUILD_DIR IMAGE_ROOT" >&2
    exit 2
fi

# Mesa 26.1.6 source digest from Alpine's 3.24-stable mesa APKBUILD.
version=26.1.6
sha=6746b73f5b87e8ff3723eee586b4b5f033dbe6d13cd0309d743b7fa484c350268859ec8ff21aadcbca7a04070cdaa7828146dd28dde4b1935bb879891d687f0b
archive=$(realpath "$1")
mkdir -p "$2"
work=$(realpath "$2")
root=$(realpath "$3")
test -f "$root/etc/alpine-release"
printf '%s  %s\n' "$sha" "$archive" | sha512sum -c -

source="$work/mesa-$version"
build="$work/build"
if [ ! -f "$source/meson.build" ]; then
    tar -xJf "$archive" -C "$work"
fi
meson setup "$build" "$source" --prefix=/opt/dsh-mesa --libdir=lib \
    --buildtype=release --strip \
    -Dplatforms=x11 -Dgallium-drivers=virgl,softpipe -Dvulkan-drivers= \
    -Dglx=dri -Degl=enabled -Dgbm=enabled -Dgles2=enabled \
    -Dllvm=disabled -Dvideo-codecs= -Dgallium-va=disabled
meson compile -C "$build"
stage=$(mktemp -d "$work/stage.XXXXXX")
trap 'rm -rf "$stage"' EXIT
DESTDIR="$stage" meson install --no-rebuild -C "$build"
mesa="$stage/opt/dsh-mesa"
test -f "$mesa/lib/dri/virtio_gpu_dri.so"
sudo install -d "$root/opt/dsh-mesa/lib"
sudo cp -a "$mesa"/lib/*.so* "$mesa/lib/dri" "$mesa/lib/gbm" "$root/opt/dsh-mesa/lib/"
sudo cp -a "$mesa/include" "$root/opt/dsh-mesa/"
sudo cp -a "$mesa/lib/pkgconfig" "$root/opt/dsh-mesa/lib/"
sudo install -Dm644 "$mesa/share/drirc.d/00-mesa-defaults.conf" \
    "$root/opt/dsh-mesa/share/drirc.d/00-mesa-defaults.conf"
sudo install -Dm644 "$source/docs/license.rst" "$root/opt/dsh-mesa/LICENSE"
sudo chown -hR root:root "$root/opt/dsh-mesa"
