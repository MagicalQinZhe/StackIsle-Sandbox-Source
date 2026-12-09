# StackIsle 1.5.8 (158) sandbox source

Start with the [build 149 source instructions](../1.4.9-build149/README.md)
and the [component and license inventory](../../README.md). Apply
`patches/kernarium-ios-keyboard-viewport.patch` after the build 149 Kernarium
patch. The added change updates the guest display viewport when the iOS
keyboard appears or disappears.

Use the sources and build recipes under `sandbox` in this directory for the
GPL-covered guest components. This includes the terminal, desktop, translated
interface strings, and their library sources. Build them in a disposable
ARM64 Alpine staging root with the same prerequisites as build 147.

```sh
git -C "$KERNARIUM_CHECKOUT" apply --check "$PWD/patches/kernarium-ios-keyboard-viewport.patch"
git -C "$KERNARIUM_CHECKOUT" apply "$PWD/patches/kernarium-ios-keyboard-viewport.patch"
sh sandbox/image/build-released-components.sh "$ALPINE_ARM64_ROOT" "$KERNARIUM_CHECKOUT"
```

Use the packaged WebKit backend configuration for this build. The released AOT
input list, component licenses, and root filesystem identity are recorded
under [provenance](provenance/). The matching iOS application changes are in
the [build 158 iOS host source][host].

[host]: https://github.com/MagicalQinZhe/StackIsle-Source/tree/main/releases/1.5.8-build158
