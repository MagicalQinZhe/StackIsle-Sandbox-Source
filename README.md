# StackIsle Sandbox source for 1.3.9 (139)

[StackIsle 1.6.0 (160) sandbox source](releases/1.6.0-build160/)

[StackIsle 1.5.8 (158) sandbox source](releases/1.5.8-build158/)

[StackIsle 1.4.6 (147) sandbox source](releases/1.4.6-build147/)

本仓库提供栈屿 1.3.9（139）内置沙箱随包分发的 GPL、LGPL 及构建相关组件的源码、补丁和版本记录。许可证以原始文件、上游源码和 [许可证目录](licenses/) 为准。iOS 宿主的源码变更见 [StackIsle-Source](https://github.com/MagicalQinZhe/StackIsle-Source)。

This repository provides source and build inputs for GPL/LGPL components distributed in the StackIsle 1.3.9 (139) sandbox. The original files and upstream archives carry their respective licenses.

## Source and build inputs

| Component | Upstream source | Changes and build inputs |
| --- | --- | --- |
| Kernarium Linux runtime and its iOS integration | [Kernarium at `9bda5e83127a1d56970eabe15f68be02083cfc22`](https://github.com/imxieyi/Kernarium/tree/9bda5e83127a1d56970eabe15f68be02083cfc22) | [Kernarium patch](patches/kernarium-ios.patch), [iOS GPU sources and trees](provenance/ios-gpu-manifest.tsv) |
| Linux 6.18.60 UML kernel | [Linux stable at `f45ed76d6791cf72ff1265ee93511175bbbc2f18`](https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git/tree/?id=f45ed76d6791cf72ff1265ee93511175bbbc2f18) | [Kernel patch](patches/linux-6.18.60-darwin-uml.patch), [kernel config](provenance/linux-kernel.config), [verified source tree and release artifact record](provenance/kernel-artifact.json) |
| DSH Go embedded runtime | [DSH Go at `bea3883bb0ad668dd75f71c2bef0e7231a090fa5`](https://github.com/ccch1mneyyy/dsh-Go/tree/bea3883bb0ad668dd75f71c2bef0e7231a090fa5) | [Runtime patch](patches/dsh-go-embedded-runtime.patch) |
| StackIsle native guest desktop, terminal, UI library, preview and media components | [Source files](sandbox/guest/) | [Guest component build recipe](sandbox/image/build-released-components.sh) |
| Openbox 3.6.1 and GNOME Console 50.0 | [Openbox](https://openbox.org/dist/openbox/openbox-3.6.1.tar.gz), [Console](https://download.gnome.org/sources/gnome-console/50/gnome-console-50.0.tar.xz) | [Openbox build](sandbox/image/build-openbox.sh), [Console build](sandbox/image/build-console.sh), and the adjacent patch files |
| GTK 4.22.4 and X.Org Server 21.1.26 | [GTK](https://download.gnome.org/sources/gtk/4.22/gtk-4.22.4.tar.xz), [X.Org Server](https://www.x.org/releases/individual/xserver/xorg-server-21.1.26.tar.xz) | [GTK build](sandbox/image/build-gtk-present.sh), [X.Org build](sandbox/image/build-xorg-present.sh), and the adjacent patch files |
| Boot ramdisk programs | [BusyBox 1.38.0](https://www.busybox.net/downloads/busybox-1.38.0.tar.bz2), [e2fsprogs 1.47.4](https://cdn.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.4/e2fsprogs-1.47.4.tar.xz) | [Boot archive identity](provenance/boot-base.env) and Kernarium's `tools/rootfs/boot-ramdisk` files |
| Alpine 3.24.4 packages | [Alpine aports](https://gitlab.alpinelinux.org/alpine/aports) | [Installed package versions, licenses, and exact aports commit references](provenance/alpine-packages.tsv) |

The paths in [the AOT manifest](provenance/Linux-AOT-Components.json) identify the executables and libraries compiled into the release's AOT artifact. Openbox, GTK and X.Org use local builds, which are documented above alongside the installed-package inventory. The Kernel UML patch was replayed against its pinned source tree and matched `ee913342fecf9f7f9836b616f5c605a036da0098`, the tree in the shipped kernel's artifact record.

## Apply the release changes

From this repository's root:

```sh
mkdir -p upstream
git clone https://github.com/imxieyi/Kernarium.git upstream/kernarium
git -C upstream/kernarium checkout --detach 9bda5e83127a1d56970eabe15f68be02083cfc22
git -C upstream/kernarium apply --check ../../patches/kernarium-ios.patch
git -C upstream/kernarium apply ../../patches/kernarium-ios.patch

git clone https://github.com/ccch1mneyyy/dsh-Go.git upstream/dsh-go
git -C upstream/dsh-go checkout --detach bea3883bb0ad668dd75f71c2bef0e7231a090fa5
git -C upstream/dsh-go apply ../../patches/dsh-go-embedded-runtime.patch
```

For Linux, check out the tagged stable source matching the recorded upstream commit, apply `patches/linux-6.18.60-darwin-uml.patch`, and use the recorded kernel configuration with Kernarium's `kernel/mainline-6.18/build/build-kernel.sh`. The local C components can be rebuilt in a disposable ARM64 Alpine staging root:

```sh
sh sandbox/image/build-released-components.sh ALPINE_ARM64_ROOT upstream/kernarium
```

To compile the 98 listed AOT entries from an EROFS image containing the released binaries:

```sh
python3 upstream/kernarium/tools/aot/linux_artifact.py build \
  --rootfs SYSTEM.erofs --dump-erofs /path/to/dump.erofs \
  --library-list provenance/aot-library-list.txt \
  --local-notices sandbox/image/aot-local-notices.json --out AOT_OUTPUT
```

[Support and source questions](https://github.com/MagicalQinZhe/StackIsle/issues)
