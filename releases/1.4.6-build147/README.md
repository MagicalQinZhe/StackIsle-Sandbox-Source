# StackIsle 1.4.6 (147) sandbox source

This release uses WebKit as the iOS browser backend. The X.Org Present change in
`sandbox/image/xorg` releases the old direct-present window layer after a completed
fullscreen KMS page flip. The release retains its standard Metal GPU backend and
the ANGLE compatibility provider.

Use the [1.3.9 source notes](../../README.md) for source archives, build instructions,
and licenses shared with the preceding release. For this build, use the source files
and patches in this release directory when they replace the older inputs. The
[147 iOS host source](https://github.com/MagicalQinZhe/StackIsle-Source/tree/main/releases/1.4.6-build147)
has the iOS build instructions.

The Kernarium compatibility patch is against `9bda5e83127a1d56970eabe15f68be02083cfc22`.
From this release directory, apply it to a checkout of that revision. The guest
rebuild commands take a disposable ARM64 Alpine staging root.

```sh
release_dir="$PWD"
git -C "$KERNARIUM_CHECKOUT" apply "$release_dir/patches/kernarium-ios-compat.patch"
sh sandbox/image/build-released-components.sh "$ALPINE_ARM64_ROOT" "$KERNARIUM_CHECKOUT"
sh sandbox/image/build-xorg-present.sh "$ALPINE_ARM64_ROOT"
```

The bundled ANGLE package is [EdgeFirstAI 2.1.28252](https://github.com/EdgeFirstAI/angle/releases/tag/v2.1.28252),
built from [ANGLE c053bf85793bbb83016b1196d04e5df3594b9bcc](https://chromium.googlesource.com/angle/angle/+/c053bf85793bbb83016b1196d04e5df3594b9bcc).

The AOT records in `provenance` describe the 97 ELF inputs and the exact root filesystem
identity used by the shipped build. Pass `DSH_BROWSER_BACKEND=webkit` when packaging the
guest filesystem.
