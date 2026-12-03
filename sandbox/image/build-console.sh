#!/bin/sh
set -eu

root=$1
version=50.0
stamp="$root/usr/local/share/dsh-sandbox/console-build.sha256"
mobile_patch="$(dirname "$0")/console-mobile.patch"
recipe=$(cat "$0" "$mobile_patch" | sha256sum | cut -d ' ' -f 1)
if [ -f "$stamp" ] && [ "$(cat "$stamp")" = "$recipe" ]; then
    exit 0
fi

build=$(sudo mktemp -d "$root/tmp/dsh-console.XXXXXX")
installed_deps=
cleanup() {
    sudo rm -rf "$build"
    if [ -n "$installed_deps" ]; then
        sudo apk --root "$root" --no-network del .dsh-console-build
    fi
}
trap cleanup EXIT

url="https://download.gnome.org/sources/gnome-console/${version%%.*}/gnome-console-$version.tar.xz"
checksum=bf8f01e0ca37e894517577941c6b1b113a628a0fc6249bda66ab9cd19d96a8e4dff2c8c5990a21697e3599efaf51a39618dc5164f76ae8ebb1fcba7339101f60
if [ -n "${DSH_CONSOLE_TARBALL:-}" ]; then
    sudo cp "$DSH_CONSOLE_TARBALL" "$build/source.tar.xz"
else
    sudo wget -O "$build/source.tar.xz" "$url"
fi
printf '%s  %s\n' "$checksum" "$build/source.tar.xz" | sudo sha512sum -c -
sudo cp "$mobile_patch" "$build/mobile.patch"
sudo apk --root "$root" --timeout 60 --no-cache add --virtual .dsh-console-build \
    desktop-file-utils gettext-dev glib-dev gsettings-desktop-schemas-dev gtk4.0-dev \
    libadwaita-dev libgtop-dev meson pcre2-dev sassc vte3-dev
installed_deps=1

sudo chroot "$root" sh -e -c '
    cd "$1"
    tar -xf source.tar.xz
    cd "gnome-console-$2"
    patch -p1 < ../mobile.patch
    meson setup output --prefix=/usr --buildtype=release -Db_lto=true -Dtests=false
    ninja -C output -j4 src/kgx
    install -m755 output/src/kgx /usr/bin/kgx
    strip --strip-unneeded /usr/bin/kgx
' sh "/tmp/$(basename "$build")" "$version"
sudo install -d "$(dirname "$stamp")"
printf '%s\n' "$recipe" | sudo tee "$stamp" >/dev/null
