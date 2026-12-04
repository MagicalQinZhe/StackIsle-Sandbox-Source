# Sourced by image preparation and iOS packaging.
browser_backend=${DSH_BROWSER_BACKEND:-chromium}
case "$browser_backend" in
    chromium|webkit) ;;
    *) echo "DSH_BROWSER_BACKEND must be chromium or webkit." >&2; exit 2 ;;
esac

if [ "$browser_backend" = webkit ] && [ -n "${DSH_CHROMIUM_BINARY:-}" ]; then
    echo "The WebKit image cannot include a Chromium binary." >&2
    exit 2
fi
