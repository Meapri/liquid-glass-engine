# Liquid Glass for GTK 4 and libadwaita

Header bars, sidebars and popovers of unmodified GTK 4 applications become glass of the compositor (`lumen_glass_v1`).
Documents and everything else stay opaque. Without the compositor's glass an application looks as it always did.

## Build, test, install

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build -j4
cmake --install build                       # ~/.local/lib/gio/modules, both files
```

Then set `GIO_EXTRA_MODULES` to that directory for the session, as an absolute path (GLib does not expand `~`), for example in
`~/.config/environment.d/`: `GIO_EXTRA_MODULES=${HOME}/.local/lib/gio/modules`. Applications started afterwards have it.

- `LUMEN_GTK4_GLASS=0` switches it off for one process, `LUMEN_GTK4_GLASS_DEBUG=1` logs every request to stderr.
- `tests/hyprland/run.sh OUTDIR apps.sh` runs real applications in a private headless Hyprland (needs the compositor's build).
  `MODE=dark`, `LOOK=user` (with the user's own gtk.css) and `APPS="editor calculator pavucontrol sidebar"` select what.

## How it gets in

GTK 4 has no `GTK_MODULES`, and `LD_PRELOAD` would reach every process. GLib loads GIO modules when a program first needs an
extension, which every GTK application does while it starts.

- `liblumen-gtk4-glass.so` is the module. It needs libc alone. If GTK 4 is not among the libraries of the process it returns
  (about 2 us) and GLib unloads it. Do not run `gio-querymodules` on the directory: it is not needed.
- `lumen-gtk4-glass-core.so` is the bridge, loaded by the module, from its own directory, only where GTK 4 already is.
  Without a `lib` prefix GLib does not take it for a module.

## How it works

- `src/bridge.cpp`: emission hooks on `map` and `unmap` find windows and popovers. Each is looked at in the layout phase of its
  frame clock, after GTK has allocated. That phase only runs when size, children or style changed, so an idle window costs nothing.
- Accents: the top bar of an `AdwToolbarView`, any other `GtkHeaderBar` or `AdwHeaderBar`, `.sidebar-pane`, `.navigation-sidebar`,
  and the `contents` of a `GtkPopover`. Not: what lies over the window's own content (dialogs, sheets, overlays, collapsed
  sidebars, bars with content scrolling below them).
- Bounds, shadow margin and corner radius are asked of GTK. No size is written down anywhere.
- `src/client.cpp`: `prepare`, `prepared`, `activate` with a frame, `active`. Only then does the window get `.lumen-glass-active`
  and lose its paint behind the accents. A refusal, revocation or missing global takes the class off again. Three attempts, then rest.
- The window's background is not removed but painted around the accents, in the application's own color. So no content can
  become transparent, whatever it consists of.
- `backdrop_tone`: a version 2 client is expected to follow. The compositor turns the glass light or dark to suit the backdrop,
  and the bridge turns the ink of the accents with it.
