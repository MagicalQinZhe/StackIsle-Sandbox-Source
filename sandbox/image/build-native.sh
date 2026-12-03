#!/bin/sh
set -eu

source_dir=$1
root=$2
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"

cc -O2 -Wall -Wextra -Werror -fPIC -shared -Wl,-soname,libdsh-host.so.1 \
    $(pkg-config --cflags gio-2.0 json-glib-1.0) "$source_dir/host-client.c" \
    -o libdsh-host.so.1 $(pkg-config --libs gio-2.0 json-glib-1.0)
ln -s libdsh-host.so.1 libdsh-host.so
cc -O2 -Wall -Wextra -Werror -fPIC -shared -Wl,-soname,libdsh-media.so.1 \
    $(pkg-config --cflags dsh-ui gio-2.0 json-glib-1.0) -I "$source_dir" \
    "$source_dir/host-media.c" -o libdsh-media.so.1 -L . -ldsh-host \
    $(pkg-config --libs dsh-ui) -ldsh-gpu-image
ln -s libdsh-media.so.1 libdsh-media.so

for library in host media; do
    install -Dm755 "libdsh-$library.so.1" "$root/usr/local/lib/libdsh-$library.so.1"
    ln -sfn "libdsh-$library.so.1" "$root/usr/local/lib/libdsh-$library.so"
done
install -Dm644 "$source_dir/host-client.h" "$root/usr/local/include/dsh-host.h"
install -Dm644 "$source_dir/host-media.h" "$root/usr/local/include/dsh-media.h"
mkdir -p "$root/usr/local/lib/pkgconfig"
cat > "$root/usr/local/lib/pkgconfig/dsh-host.pc" <<'PC'
prefix=/usr/local
libdir=${prefix}/lib
includedir=${prefix}/include

Name: DSH Host
Description: Asynchronous access to DSH host device services
Version: 1.0
Requires: gio-2.0 json-glib-1.0
Libs: -L${libdir} -ldsh-host
Cflags: -I${includedir}
PC
cat > "$root/usr/local/lib/pkgconfig/dsh-media.pc" <<'PC'
prefix=/usr/local
libdir=${prefix}/lib
includedir=${prefix}/include

Name: DSH Media
Description: DSH GTK4 controls for host audio and video
Version: 1.0
Requires: gtk4
Libs: -L${libdir} -ldsh-media
Cflags: -I${includedir}
PC
cc -O2 -Wall -Wextra -Werror $(pkg-config --cflags dsh-ui dsh-media) \
    "$source_dir/media-player.c" -o dsh-player $(pkg-config --libs dsh-ui dsh-media)
install -Dm755 dsh-player "$root/usr/local/bin/dsh-player"
flags="dsh-ui dsh-host dsh-media dsh-gpu-image"
cc -O2 -Wall -Wextra -Werror $(pkg-config --cflags $flags) \
    "$source_dir/components-demo.c" -o dsh-components $(pkg-config --libs $flags) -lm
install -Dm755 dsh-components "$root/usr/local/bin/dsh-components"
cc -O2 -Wall -Wextra -Werror -DDSH_GTK_MODULE -fPIC -shared -Wl,-z,defs \
    $(pkg-config --cflags $flags) "$source_dir/components-demo.c" -o components.so \
    $(pkg-config --libs $flags) -lm
install -Dm644 components.so "$root/usr/local/lib/dsh-sandbox/gtk-apps/components.so"
cc -O2 -Wall -Wextra -Werror $(pkg-config --cflags libadwaita-1 gmodule-2.0) \
    "$source_dir/gtk-app.c" -o dsh-gtk-app $(pkg-config --libs libadwaita-1 gmodule-2.0)
install -Dm755 dsh-gtk-app "$root/usr/local/bin/dsh-gtk-app"
cc -O2 -Wall -Wextra -Werror $(pkg-config --cflags dsh-ui) \
    "$source_dir/files-native.c" -o dsh-files $(pkg-config --libs dsh-ui)
install -Dm755 dsh-files "$root/usr/local/bin/dsh-files"
cc -O2 -Wall -Wextra -Werror $(pkg-config --cflags gtk+-3.0 gio-unix-2.0 json-glib-1.0 xrandr x11 cairo-xlib) \
    "$source_dir/desktop.c" "$source_dir/desktop-launch.c" -o dsh-desktop \
    $(pkg-config --libs gtk+-3.0 gio-unix-2.0 json-glib-1.0 xrandr x11 cairo-xlib)
install -Dm755 dsh-desktop "$root/usr/local/bin/dsh-desktop"
