# Liquid Glass for Firefox

Makes the top 84 pt of Firefox (tabs and address bar) truly transparent, so the engine can put its glass behind them. No color keying, so no halos around letters. Everything below stays opaque.

Built and tested with Firefox 162.0.2, Hyprland 0.57.2, 1.5x scale, normal density, horizontal tabs.

| File | Purpose |
|---|---|
| `userChrome.css` | the transparent bar, the translucent capsules on it, the opaque rest |
| `user-glass.js` | three settings, for `user.js` |
| `install-firefox.sh` | puts both into a profile, and takes them out again |

## Install

The style and the compositor rule belong together. Without the rule the bar shows the bare desktop.

**1. The profile**

```sh
./install-firefox.sh --dry-run     # shows the change
./install-firefox.sh               # default profile, or name one: ./install-firefox.sh PROFILE
```

It writes one marked block into `chrome/userChrome.css` and one into `user.js`, and leaves the rest of both files alone. Running it again only updates the blocks. The first change to a file saves it as `*.before-liquid-glass`.

**2. The rule.** It needs a build of the plugin that knows `set_window_rules` (`make install` in `compositor/`). Put it in `~/.config/hypr/config/lumenglass.lua` after the `lg.configure(...)` check:

```lua
if M.active and lg.set_window_rules then
    local ok, err = lg.set_window_rules({
        {
            match = "^firefox$",
            exclude_fullscreen = true,
            regions = {
                { edge = "top", size = 84, inset = 0, radius = 0, profile = "balanced_optical", mode = "alpha" },
            },
        },
    })
    if not ok then print("lumenglass: " .. tostring(err)) end
end
```

With `inset = 0` and `radius = 0` the upper corners of the bar are those of the window, whatever Hyprland's `rounding` and `rounding_power` are, and square in a maximized one.

`set_window_rules` replaces all rules. If you have others, add this entry to that table instead of calling it twice. It takes the place of a `chroma_key` rule for Firefox: keep only one of the two.

**3.** `hyprctl reload`, then restart Firefox.

**Remove:** `./install-firefox.sh --uninstall`, take the rule out, restart Firefox.

## Settings

| Setting | Value | Why |
|---|---|---|
| `toolkit.legacyUserProfileCustomizations.stylesheets` | `true` | loads `userChrome.css` |
| `browser.tabs.inTitlebar` | `1` | the window is only transparent with the tabs in the title bar |
| `widget.wayland.opaque-region.enabled` | `true` (default) | tells the compositor that the page is opaque |

- `widget.wayland.opaque-region.enabled-for-transparent-windows` **does not exist** in Firefox 162. It is not needed: Firefox leaves the transparent bar out of the opaque region by itself.
- Keep `browser.tabs.allow_transparent_browser` at `false`, its default.
- Firefox dims the path of an address to 58% of its ink. With glass that is still 5.0 : 1 or better.

## Look

The bar itself is fully clear. Whatever carries ink sits on a translucent capsule, so it stays readable whatever lies behind the window: the active tab (72% light, 83% dark), the address (88%, 91%), and a faint one under idle tabs and buttons (26%, 46%). The values are the `--glass-*` lines at the top of `userChrome.css`.

## What it does in each case

| Case | Result |
|---|---|
| Light, dark, Firefox's own Light and Dark themes | glass |
| Inactive window | same glass, pills and text, only the window buttons fade |
| Window theme differs from the desktop, private window on a light desktop | glass with a translucent veil, because the glass itself follows the desktop |
| Fullscreen, by F11, by the compositor or by a page | Firefox's own solid bar |
| Bookmarks bar | opaque, starts exactly where the glass ends |
| Menu bar shown | glass on menu and tabs, the address bar is solid because it leaves the 84 pt |
| Address bar open | field and results opaque |
| Vertical tabs | glass on the 40 pt toolbar, the sidebar is opaque |
| Add-on themes, high contrast, reduced transparency, native title bar | untouched |

## After a Firefox update

Element and token names can change. Look at a new window over a colorful wallpaper:

1. Tabs and address bar show glass, the page and the bookmarks bar show no wallpaper.
2. F11, then the pointer at the top edge: the bar is solid.
3. `#navigator-toolbox` is still 84 pt high (Browser Toolbox). If not, change `size`. Too large does no harm over opaque parts, too small leaves a strip of bare desktop.
