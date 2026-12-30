-- Private test session: one 1920x1200 output at 1.5x, no decoration of any kind.
hl.monitor({ output = "", mode = "1920x1200@60", position = "0x0", scale = 1.5 })
hl.config({
    general = { gaps_in = 0, gaps_out = 0, border_size = 0 },
    decoration = { rounding = 0, blur = { enabled = true }, shadow = { enabled = false } },
    animations = { enabled = false },
    misc = { disable_hyprland_logo = true, disable_splash_rendering = true, force_default_wallpaper = 0 },
    ecosystem = { no_update_news = true, no_donation_nag = true },
    debug = { disable_logs = false },
})
hl.layer_rule({ name = "native-blur", match = { namespace = "^lumen-e2e$" }, blur = true, ignore_alpha = 0.2 })
require("config.lumenglass")
-- coherence.sh: a translucent, natively blurred window between the backdrop and the glass
hl.window_rule({ name = "veil", match = { class = "^veil$" }, float = true, size = { 500, 300 }, move = { 300, 60 }, opacity = 0.6 })
