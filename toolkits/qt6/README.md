# LumenGlass for Qt 6

`liblumen-qt6-glass.so` is a widget style named `lumen-glass`. It is Fusion, and it asks the compositor
(`lumen_glass_v1`) for glass behind sidebars docked left or right (`QDockWidget`) and behind menus (`QMenu`).
Everything else in a window stays opaque.

```sh
cmake -B build && cmake --build build -j && ctest --test-dir build -j8
cmake --install build --prefix ~/.local     # ~/.local/lib/qt6/plugins/styles/, no root
```

Use it with `QT_PLUGIN_PATH=$HOME/.local/lib/qt6/plugins` in the session's environment and `style=lumen-glass` in
`~/.config/qt6ct/qt6ct.conf`, or for one application with `-style lumen-glass`.
`QT_LOGGING_RULES=lumen.glass.debug=true` shows every request (KDE applications also need `QT_FORCE_STDERR_LOGGING=1`).

## How it works

- `tracker` finds the widgets and says where the glass is. A `Paint` filter clears their background, and only after
  the compositor has answered `prepared`. The `activate` with their places goes out in the same paint, so both are
  part of one `wl_surface.commit`.
- `bridge` speaks the protocol on Qt's own connection and tells the compositor which part of the window is opaque.
- Without the global, after a refusal or a revocation, in fullscreen, and off Wayland nothing is cleared: the result
  is Fusion to the pixel, which the tests compare.

`WA_TranslucentBackground` is not used. Qt fixes the format of a window's buffers before it asks the style anything,
so the plugin gives the platform window an alpha channel when it is shown, before its first buffer. The function for
that (`QWaylandWindow::setFormat`) is private, therefore:

- **After every Qt update the plugin has to be rebuilt.** Until then it is plain Fusion and says so once per process.
- A window opened while the compositor offered no glass, or without a dock, gets none until it is opened again.

Left alone: windows with transparency of their own, with OpenGL, Vulkan, video or Qt Quick in them, menus with a
style sheet, floating docks, and docks at the top or bottom.
