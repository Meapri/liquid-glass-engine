// Liquid Glass for Firefox 162. install-firefox.sh keeps these lines in a marked block of user.js.

// Load chrome/userChrome.css. Off by default, and without it nothing here has any effect.
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);

// Tabs in the title bar. The default (2) lets the desktop decide; only with 1 is the window sure to be transparent.
user_pref("browser.tabs.inTitlebar", 1);

// Tells the compositor which part of the window is opaque, so it need not draw what lies behind the page.
// The default. Firefox works the region out by itself and leaves the glass bar out of it.
user_pref("widget.wayland.opaque-region.enabled", true);
