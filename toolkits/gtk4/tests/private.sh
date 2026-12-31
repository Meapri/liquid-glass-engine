#!/usr/bin/env bash
# private.sh COMMAND...   without the live session: no display, no D-Bus, no settings, a runtime directory of its own
own=$(mktemp -d); trap 'rm -rf "$own"' EXIT
env -i PATH=/usr/bin HOME="$own" XDG_RUNTIME_DIR="$own" XDG_CONFIG_HOME="$own" LC_ALL=C.UTF-8 \
    GIO_EXTRA_MODULES="$GIO_EXTRA_MODULES" LUMEN_GTK4_GLASS="${LUMEN_GTK4_GLASS:-}" LUMEN_GTK4_GLASS_DEBUG="${LUMEN_GTK4_GLASS_DEBUG:-}" \
    DBUS_SESSION_BUS_ADDRESS=disabled: GSETTINGS_BACKEND=memory GDK_DEBUG=no-portals ${WRAP:-} "$@"
