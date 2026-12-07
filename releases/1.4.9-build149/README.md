# StackIsle 1.4.9 (149) sandbox source

Start with the [build 147 sources and build instructions](../1.4.6-build147/README.md).
Use the updated `sandbox/guest/desktop.c` from this directory in the same guest
build. The launcher now skips the X11 startup cover for desktop entries served
by the native WebKit browser.

Apply `patches/kernarium-native-window.patch` after the build 147 Kernarium
compatibility patch, starting from the same pinned Kernarium revision.
The runtime aligns the requested window to the host page size and tries an
available address range when ordinary placement fails.

Use the build 147 package list and build instructions to rebuild the guest for
ARM64 Alpine with `DSH_BROWSER_BACKEND=webkit`. Regenerate the Linux AOT artifact
from the resulting filesystem and rebuild Kernarium for that artifact. The
build 149 artifact and per-ELF manifests are under `provenance`. Compared with
build 147, the desktop executable is the only changed AOT input.

See the [matching iOS host source][host] for the Flutter app and iOS patches.

[host]: https://github.com/MagicalQinZhe/StackIsle-Source/tree/main/releases/1.4.9-build149
