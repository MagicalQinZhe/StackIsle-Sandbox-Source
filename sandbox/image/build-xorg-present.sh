#!/bin/sh
set -eu

image=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
input="$image/xorg"
abi="$image/../../upstream/kernarium/darwin/device/gpu/dsh_window_frame.h"
version=21.1.26
digest=dbf13bcfc3f6bcc0d2ad201d993003d0f4e583f1eae8e39f9a4c13418ac1ce459ba3f1f79a060b98f6731839048e1962b2f03e6aaf1b03b3fa83bdfc01eddd86
server=usr/libexec/Xorg
glamor=usr/lib/xorg/modules/libglamoregl.so
modesetting=usr/lib/xorg/modules/drivers/modesetting_drv.so
manifest=usr/local/share/dsh-sandbox/xorg-direct-present
recipe=$(cat "$image/build-xorg-present.sh" "$input/direct-present.patch" "$input/present-direct.c" "$abi" |
    sha256sum | cut -d ' ' -f 1)

if [ "${1:-}" = --recipe ]; then
    printf '%s\n' "$recipe"
    exit 0
fi
if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "Usage: $0 IMAGE_ROOT [PREPARED_ALPINE_SDK]" >&2
    exit 2
fi

root=$(realpath "$1")
sdk=$(realpath "${2:-$root}")
if [ -f "$root/$manifest" ] && (
    cd "$root"
    test "$(sed -n '1p' "$manifest")" = "$recipe" &&
        sed '1d' "$manifest" | sha256sum -c --status
); then
    exit 0
fi

test -f "$sdk/etc/alpine-release"
build=$(sudo mktemp -d "$sdk/tmp/dsh-xorg.XXXXXX")
installed_deps=
cleanup() {
    sudo rm -rf "$build"
    if [ -n "$installed_deps" ]; then
        sudo apk --root "$sdk" --no-network del .dsh-xorg-build
    fi
}
trap cleanup EXIT

if [ -n "${DSH_XORG_TARBALL:-}" ]; then
    sudo cp "$DSH_XORG_TARBALL" "$build/source.tar.xz"
else
    sudo wget -O "$build/source.tar.xz" \
        "https://www.x.org/releases/individual/xserver/xorg-server-$version.tar.xz"
fi
printf '%s  %s\n' "$digest" "$build/source.tar.xz" | sudo sha512sum -c -
sudo install -m644 "$input/direct-present.patch" "$build/direct-present.patch"
sudo install -m644 "$input/present-direct.c" "$build/present-direct.c"
sudo install -m644 "$abi" "$build/dsh_window_frame.h"

if [ "$#" -eq 1 ]; then
    sudo apk --root "$sdk" --timeout 60 --no-cache add --virtual .dsh-xorg-build \
        build-base eudev-dev libdrm-dev libepoxy-dev libpciaccess-dev libx11-dev libxau-dev \
        libxcb-dev libxcvt-dev libxdmcp-dev libxext-dev libxfont2-dev libxkbfile-dev libxshmfence-dev \
        mesa-dev meson nettle-dev ninja pixman-dev xkbcomp-dev xorgproto xtrans
    installed_deps=1
fi

sudo chroot "$sdk" /bin/sh -e -c '
    cd "$1"
    tar -xf source.tar.xz
    cd "xorg-server-$2"
    patch -p1 < ../direct-present.patch
    cp ../present-direct.c ../dsh_window_frame.h present/
    export CFLAGS="-O2 -Wno-error=array-bounds"
    export LDFLAGS="-Wl,-z,lazy"
    meson setup build --prefix=/usr --libdir=lib --buildtype=plain \
        -Dxorg=true -Dxephyr=false -Dxnest=false -Dxvfb=false -Dxwin=false \
        -Dglamor=true -Dglx=true -Dxdmcp=true -Dxdm-auth-1=true -Dxcsecurity=true \
        -Dsecure-rpc=false -Dipv6=true -Dxkb_dir=/usr/share/X11/xkb -Dxkb_output_dir=/var/lib/xkb \
        -Dlisten_tcp=false -Dlisten_unix=true -Dlisten_local=true -Dsuid_wrapper=true \
        -Dpciaccess=true -Dudev=true -Dhal=false -Dsystemd_logind=false -Ddpms=true \
        -Ddri1=false -Ddri2=true -Ddri3=true \
        -Ddefault_font_path=/usr/share/fonts/misc,/usr/share/fonts/100dpi:unscaled,/usr/share/fonts/75dpi:unscaled,/usr/share/fonts/TTF,/usr/share/fonts/Type1
    ninja -C build -j "$3" hw/xfree86/Xorg hw/xfree86/glamor_egl/libglamoregl.so \
        hw/xfree86/drivers/modesetting/modesetting_drv.so
' sh "/tmp/${build##*/}" "$version" "${DSH_BUILD_JOBS:-4}"

outputs="$build/xorg-server-$version/build/hw/xfree86"
sudo install -Dm755 "$outputs/Xorg" "$root/$server"
sudo install -Dm755 "$outputs/glamor_egl/libglamoregl.so" "$root/$glamor"
sudo install -Dm755 "$outputs/drivers/modesetting/modesetting_drv.so" "$root/$modesetting"
(
    cd "$root"
    printf '%s\n' "$recipe"
    sha256sum "$server" "$glamor" "$modesetting"
) | sudo tee "$build/manifest" >/dev/null
sudo install -Dm644 "$build/manifest" "$root/$manifest"
