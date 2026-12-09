#!/bin/sh
set -eu

source_dir=$1
prefix=$2
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"

glib-compile-resources --sourcedir "$source_dir" --generate-source --target ui-resources.c \
    "$source_dir/ui.gresource.xml"
cc -O2 -Wall -Wextra -fPIC -shared -Wl,-soname,libdsh-ui.so.1 \
    $(pkg-config --cflags libadwaita-1 gtk4-x11 x11) "$source_dir/ui.c" "$source_dir/ui-file-picker.c" "$source_dir/ui-popup.c" ui-resources.c \
    $(pkg-config --libs libadwaita-1 gtk4-x11 x11) -o libdsh-ui.so.1
ln -s libdsh-ui.so.1 libdsh-ui.so
cc -O2 -Wall -Wextra -Werror -fPIC -shared -Wl,-z,defs \
    $(pkg-config --cflags gtk4 x11) "$source_dir/gtk-native-present.c" \
    -o libdsh-gtk-present.so $(pkg-config --libs gtk4 x11) -ldl
g-ir-scanner --quiet --warn-all --namespace=DshUI --nsversion=1.0 \
    --identifier-prefix=DshUI --symbol-prefix=dsh_ui --include=Gtk-4.0 --include=Adw-1 \
    --pkg=libadwaita-1 --pkg=gtk4-x11 --pkg=x11 --library=dsh-ui -L . -I "$source_dir" \
    "$source_dir/ui.h" "$source_dir/ui.c" "$source_dir/ui-file-picker.c" "$source_dir/ui-popup.c" -o DshUI-1.0.gir
g-ir-compiler DshUI-1.0.gir -o DshUI-1.0.typelib

install -Dm755 libdsh-ui.so.1 "$prefix/usr/local/lib/libdsh-ui.so.1"
install -Dm755 libdsh-gtk-present.so "$prefix/usr/local/lib/libdsh-gtk-present.so"
ln -sfn libdsh-ui.so.1 "$prefix/usr/local/lib/libdsh-ui.so"
install -Dm644 "$source_dir/ui.h" "$prefix/usr/local/include/dsh-ui.h"
install -Dm644 DshUI-1.0.typelib "$prefix/usr/lib/girepository-1.0/DshUI-1.0.typelib"
install -Dm644 DshUI-1.0.gir "$prefix/usr/local/share/gir-1.0/DshUI-1.0.gir"
mkdir -p "$prefix/usr/local/lib/pkgconfig"
cat > "$prefix/usr/local/lib/pkgconfig/dsh-ui.pc" <<'PC'
prefix=/usr/local
libdir=${prefix}/lib
includedir=${prefix}/include

Name: DSH UI
Description: Touch components for DSH Linux applications
Version: 1.0
Requires: libadwaita-1
Libs: -L${libdir} -ldsh-ui
Cflags: -I${includedir}
PC
