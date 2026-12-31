
-- every application at the same place, over a vivid backdrop
for _, class in ipairs({ "org.gnome.TextEditor", "org.gnome.Calculator", "org.pulseaudio.pavucontrol", "dev.lumen.Sidebar" }) do
    hl.window_rule({ name = class, match = { class = "^" .. class .. "$" }, float = true, move = { 200, 80 } })
end
