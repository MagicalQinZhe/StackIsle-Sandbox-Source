#!/bin/sh
set -eu

root=$1
stamp="$root/usr/local/share/dsh-sandbox/openbox-build.sha256"
mobile_patch="$(dirname "$0")/openbox-mobile.patch"
recipe=$(cat "$0" "$mobile_patch" | sha256sum | cut -d ' ' -f 1)
if [ -f "$stamp" ] && [ "$(cat "$stamp")" = "$recipe" ]; then
    exit 0
fi

build=$(sudo mktemp -d "$root/tmp/dsh-openbox.XXXXXX")
installed_deps=
cleanup() {
    sudo rm -rf "$build"
    if [ -n "$installed_deps" ]; then
        sudo apk --root "$root" --no-network del .dsh-openbox-build
    fi
}
trap cleanup EXIT

url=https://openbox.org/dist/openbox/openbox-3.6.1.tar.gz
checksum=8b4ac0760018c77c0044fab06a4f0c510ba87eae934d9983b10878483bde7ef7
if [ -n "${DSH_OPENBOX_TARBALL:-}" ]; then
    sudo cp "$DSH_OPENBOX_TARBALL" "$build/source.tar.gz"
else
    sudo wget -O "$build/source.tar.gz" "$url"
fi
printf '%s  %s\n' "$checksum" "$build/source.tar.gz" | sudo sha256sum -c -
sudo cp "$mobile_patch" "$build/mobile.patch"
sudo apk --root "$root" --timeout 60 --no-cache add --virtual .dsh-openbox-build \
    automake glib-dev imlib2-dev intltool libsm-dev libxcursor-dev libxext-dev libxinerama-dev \
    libxml2-dev libxrandr-dev pango-dev startup-notification-dev
installed_deps=1

sudo chroot "$root" sh -e -c '
    cd "$1"
    tar -xf source.tar.gz
    cd openbox-3.6.1
    cp /usr/share/automake-*/config.guess /usr/share/automake-*/config.sub .
    patch -p1 < ../mobile.patch
    machine=$(cc -dumpmachine)
    ./configure --build="$machine" --host="$machine" --prefix=/usr --sysconfdir=/etc --localstatedir=/var --disable-nls
    make -j4 openbox/openbox
    install -m755 openbox/.libs/openbox /usr/bin/openbox
    strip /usr/bin/openbox
    install -Dm644 COPYING /usr/local/share/licenses/dsh-openbox/COPYING
' sh "/tmp/$(basename "$build")"
sudo install -d "$(dirname "$stamp")"
printf '%s\n' "$recipe" | sudo tee "$stamp" >/dev/null
