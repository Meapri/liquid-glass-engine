#include "../lua_config.hpp"
#include "check.hpp"

#include <lua.hpp>

#include <tuple>

using namespace lumen::glass;

namespace {
struct Fake {
    OptionsV1 options;
    Palette palette;
    bool attribution = true, adaptive = true, shading = true;
    double tint = -1;
    int tinted = 0;
    ToneSets sets;
    ClearLayers clearLayers;
    int configured = 0, painted = 0;
    Result answer = Result::ok;
    WindowRules rules;
    int ruled = 0;
} fake;

bool run(lua_State* L, const char* code) {
    const bool ok = luaL_dostring(L, code) == LUA_OK;
    if (!ok)
        std::printf("  %s\n", lua_tostring(L, -1));
    lua_settop(L, 0);
    return ok;
}
} // namespace

int main() {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    lua_newtable(L);
    for (const auto& [name, fn] : {std::pair{"configure", &lua::configure}, {"set_palette", &lua::set_palette},
                                   {"ready", &lua::ready}, {"stats", &lua::stats}, {"set_window_rules", &lua::set_window_rules}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setglobal(L, "lg");
    CHECK(run(L, R"(
        light = { surface = "#fdf8fd", surfaceContainer = "#f8f1fb", rim = "#f7f2f8", caustic = "#dbcde2", sigma = { .013, .017, .01 }, guard = .39 }
        dark = { surfaceContainer = "#1d1a21", rim = "#f7f2f8", caustic = "#dbcde2", sigma = { .013, .017, .01 }, guard = .086 }
        function with(t, k, v) local c = {} for a, b in pairs(t) do c[a] = b end c[k] = v return c end
        good = { schema = 1, revision = "42", mode = "dark", seed = "#6750a4", light = light, dark = dark }
        function no(ok, message) assert(ok == nil and type(message) == "string", message) end
    )"));
    // Before the host is there: no crash, an explanation.
    CHECK(run(L, "no(lg.configure{ enabled = true }) no(lg.set_palette(good)) no(lg.set_window_rules{}) assert(lg.ready() == false) assert(next(lg.stats()) == nil)"));

    luaHost.instance = &fake;
    luaHost.configure = [](void* f, const OptionsV1* o) noexcept -> u32 {
        auto& x = *static_cast<Fake*>(f);
        ++x.configured;
        x.options = *o;
        return static_cast<u32>(x.answer);
    };
    luaHost.ready = [](void*) noexcept -> u32 { return 1; };
    luaHost.setPalette = [](void* f, Palette&& p) noexcept { static_cast<Fake*>(f)->palette = std::move(p); ++static_cast<Fake*>(f)->painted; return Result::ok; };
    luaHost.setAttribution = [](void* f, bool on) noexcept { static_cast<Fake*>(f)->attribution = on; };
    luaHost.setAdaptive = [](void* f, bool on) noexcept { static_cast<Fake*>(f)->adaptive = on; };
    luaHost.setShading = [](void* f, bool on) noexcept { static_cast<Fake*>(f)->shading = on; };
    luaHost.setGlassTint = [](void* f, double v) noexcept { static_cast<Fake*>(f)->tint = v; ++static_cast<Fake*>(f)->tinted; };
    luaHost.setToneSets = [](void* f, ToneSets&& s) noexcept { static_cast<Fake*>(f)->sets = std::move(s); };
    luaHost.setClearLayers = [](void* f, ClearLayers&& c) noexcept { static_cast<Fake*>(f)->clearLayers = std::move(c); };
    luaHost.stats = [](void*, Stats& s) { s.push_back({"d1", {Stat::Kind::integer, 7, {}}}); s.push_back({"mode", {Stat::Kind::text, 0, "dark"}}); s.push_back({"enabled", {Stat::Kind::boolean, 1, {}}}); s.push_back({"glass_tint", {Stat::Kind::real, 0, {}, 0.35}}); };

    CHECK(run(L, "assert(lg.configure{ enabled = true, budget_mib = 16, attribution = false, adaptive = false, wallpaper_shade = false, palette = good })"));
    CHECK(fake.options.enabled == 1 && fake.options.budgetMiB == 16 && !fake.attribution && !fake.adaptive && !fake.shading && fake.painted == 1);
    CHECK(fake.palette.revision == "42" && !fake.palette.isLight && fake.palette.dark.guard == 0.086F && fake.palette.light.sigma[1] == 0.017F);
    CHECK(run(L, "assert(lg.configure{ tone_follows = { menu = 'bar', ['os-tip'] = 'bubbles' }, clear_layers = { 'os-bar', 'os-osd', 'os-bubbles' } })") &&
          fake.sets == ToneSets{{"menu", "bar"}, {"os-tip", "bubbles"}} &&
          fake.clearLayers == ClearLayers{"os-bar", "os-osd", "os-bubbles"});
    CHECK(run(L, "no(lg.configure{ clear_layers = 'os-bar' }) no(lg.configure{ clear_layers = { '' } }) no(lg.configure{ clear_layers = { a = 'os-bar' } }) no(lg.configure{ clear_layers = { 1 } })"));
    CHECK(run(L, "local t = {} for i = 1, 17 do t[i] = 'a' .. i end no(lg.configure{ clear_layers = t })") && fake.clearLayers.size() == 3);
    CHECK(run(L, "no(lg.configure{ tone_follows = 'bar' }) no(lg.configure{ tone_follows = { 'bar' } }) no(lg.configure{ tone_follows = { bar = 'bar' } }) no(lg.configure{ tone_follows = { a = 1 } }) no(lg.configure{ tone_follows = { [''] = 'b' } })"));
    CHECK(run(L, "local t = {} for i = 1, 17 do t['a' .. i] = 'b' end no(lg.configure{ tone_follows = t })") && fake.sets.size() == 2);
    CHECK(run(L, "assert(lg.configure{})") && fake.sets.empty() && fake.clearLayers.empty());
    CHECK(run(L, "assert(lg.configure{}) assert(lg.ready()) local s = lg.stats() assert(s.d1 == 7 and s.mode == 'dark' and s.enabled == true and s.glass_tint == 0.35)"));
    CHECK(fake.options.enabled == 0 && fake.options.budgetMiB == 96 && fake.attribution && fake.adaptive && fake.shading); // both unless told otherwise
    CHECK(fake.tint == 0.5);
    // A slider says nothing but its value, and then nothing else changes.
    CHECK(run(L, "assert(lg.configure{ enabled = true, budget_mib = 16, adaptive = false, attribution = false, wallpaper_shade = false, tone_follows = { menu = 'bar' }, glass_tint = 0.2 })") && fake.tint == 0.2);
    for (const auto& [code, tint] : {std::pair{"assert(lg.configure{ glass_tint = 0 })", 0.0}, {"assert(lg.configure{ glass_tint = 1 })", 1.0}, {"assert(lg.configure{ glass_tint = 0.50 })", 0.5}}) {
        const int before = fake.configured;
        CHECK(run(L, code) && fake.tint == tint && fake.configured == before);
        CHECK(fake.options.enabled == 1 && fake.options.budgetMiB == 16 && !fake.attribution && !fake.adaptive && !fake.shading && fake.sets == ToneSets{{"menu", "bar"}});
    }
    const int tinted = fake.tinted;
    CHECK(run(L, "for _, v in ipairs{ -0.01, 1.01, 50, 0/0, 1/0, -1/0, '0.5', true, {} } do no(lg.configure{ glass_tint = v }) no(lg.configure{ enabled = true, glass_tint = v }) end"));
    CHECK(run(L, "no(lg.configure{ glass_tint = 0.5, adaptive = 1 })") && fake.tinted == tinted && fake.tint == 0.5);
    const int configured = fake.configured, painted = fake.painted;
    CHECK(run(L, R"(
        no(lg.configure()) no(lg.configure(1)) no(lg.configure({}, {}))
        no(lg.configure{ enabeld = true }) no(lg.configure{ enabled = 1 }) no(lg.configure{ adaptive = 1 }) no(lg.configure{ wallpaper_shade = .2 }) no(lg.configure{ [1] = true })
        for _, v in ipairs{ 0, 129, 1.5, -1, math.maxinteger, "16" } do no(lg.configure{ budget_mib = v }) end
        no(lg.configure{ enabled = true, palette = with(good, "revision", 42) })
        for _, v in ipairs{ "#12345", "red", 5, {} } do no(lg.set_palette(with(good, "light", with(light, "rim", v)))) end
        for _, v in ipairs{ { 1, 2 }, { .1, .1, 0/0 }, { .1, .1, "x" }, 3 } do no(lg.set_palette(with(good, "dark", with(dark, "sigma", v)))) end
        for _, v in ipairs{ 0, .95, 1/0, 0/0, "x" } do no(lg.set_palette(with(good, "light", with(light, "guard", v)))) end
        no(lg.set_palette(with(good, "mode", "dim"))) no(lg.set_palette(with(good, "light", nil))) no(lg.set_palette()) no(lg.set_palette(with(good, "revision", "")))
        no(lg.set_palette(with(good, "revision", ("9"):rep(65))))
        no(lg.set_palette(setmetatable({}, { __index = function() error("metamethod ran") end })))
    )"));
    CHECK(fake.configured == configured && fake.painted == painted); // nothing half applied

    // ---- set_window_rules
    luaHost.setWindowRules = [](void* f, WindowRules&& r) noexcept {
        auto& x = *static_cast<Fake*>(f);
        x.rules = std::move(r);
        ++x.ruled;
        return x.answer;
    };
    CHECK(run(L, R"(
        chrome = { match = "^(google-chrome|chromium|brave-browser|vivaldi-stable)$",
            regions = { { edge = "top", size = 84, inset = 0, radius = 12, profile = "balanced_optical", mode = "chroma_key", tolerance = 0.085, strength = 0.88 } },
            exclude_fullscreen = true }
        files = { match = "org\\.kde\\.dolphin", regions = { { edge = "left", size = 220.5 }, { edge = "bottom", size = 40, inset = 6, profile = "clear_liquid", mode = "alpha" } },
            exclude_fullscreen = false }
        assert(lg.set_window_rules{ chrome, files } == true)
    )"));
    CHECK(fake.ruled == 1 && fake.rules.size() == 2);
    if (fake.rules.size() == 2) {
        const auto& [chrome, files] = std::tie(fake.rules[0], fake.rules[1]);
        CHECK(chrome.matches("chromium") && !chrome.matches("firefox") && chrome.excludeFullscreen && chrome.regions.size() == 1);
        CHECK(chrome.regions[0] == WindowRegion{Edge::top, 84, 0, 12, Profile::balancedOptical, AccentMode::chromaKey, 0.085F, 0.88F});
        CHECK(files.matches("org.kde.dolphin") && !files.matches("org-kde-dolphin") && !files.excludeFullscreen && files.regions.size() == 2);
        CHECK(files.regions[0].edge == Edge::left && files.regions[0].size == 220.5F && files.regions[0].mode == AccentMode::chromaKey); // the rest as documented
        CHECK(files.regions[0].tolerance == 0.085F && files.regions[0].strength == 0.88F && files.regions[0].profile == Profile::balancedOptical);
        CHECK(files.regions[1] == WindowRegion{Edge::bottom, 40, 6, files.regions[0].radius, Profile::clearLiquid, AccentMode::alpha, 0.085F, 0.88F});
    }
    CHECK(run(L, R"(
        local function says(rules, ...)
            local ok, m = lg.set_window_rules(rules)
            assert(ok == nil and type(m) == "string", "accepted")
            for _, word in ipairs{ ... } do assert(m:find(word, 1, true), m .. "   lacks   " .. word) end
        end
        local function region(k, v) return { chrome, with(chrome, "regions", { with(chrome.regions[1], k, v) }) } end
        says({ with(chrome, "match", "(") }, "rules[1]", "match")
        says({ chrome, with(chrome, "match", "[z-a]") }, "rules[2]", "match")
        for _, v in ipairs{ "", 5, ("a"):rep(600), {} } do says({ with(chrome, "match", v) }, "rules[1]", "match") end
        for _, v in ipairs{ "middle", "", 1, "Top" } do says(region("edge", v), "rules[2]", "regions[1]", "edge") end
        for _, v in ipairs{ 0, 15, -84, 1025, 0/0, 1/0, "84" } do says(region("size", v), "rules[2]", "size") end
        for _, v in ipairs{ -1, 129, 0/0 } do says(region("inset", v), "inset") end
        for _, v in ipairs{ -1, 257 } do says(region("radius", v), "radius") end
        for _, v in ipairs{ "regular", 1, "" } do says(region("profile", v), "profile") end
        for _, v in ipairs{ "chroma", true } do says(region("mode", v), "mode") end
        for _, v in ipairs{ 0, .6, -1 } do says(region("tolerance", v), "tolerance") end
        for _, v in ipairs{ -.1, 1.1 } do says(region("strength", v), "strength") end
        says(region("sise", 84), "sise")
        says({ with(chrome, "regoins", {}) }, "regoins")
        says({ with(chrome, "regions", {}) }, "regions")
        says({ with(chrome, "regions", { chrome.regions[1], 5 }) }, "regions[2]")
        says({ with(chrome, "exclude_fullscreen", 1) }, "exclude_fullscreen")
        says({ { regions = chrome.regions } }, "match") says({ { match = "a" } }, "regions")
        says({ { match = "a", regions = { { edge = "top" } } } }, "size") says({ { match = "a", regions = { { size = 84 } } } }, "edge")
        says({ chrome, [3] = chrome }, "rules") says({ first = chrome }, "rules") says(chrome, "rules") says("chrome", "rules")
        local many = {} for i = 1, 65 do many[i] = chrome end says(many, "rules")
        local five = {} for i = 1, 5 do five[i] = chrome.regions[1] end says({ with(chrome, "regions", five) }, "regions")
        no(lg.set_window_rules()) no(lg.set_window_rules({}, {}))
    )"));
    CHECK(fake.ruled == 1 && fake.rules.size() == 2); // a refused list changes nothing
    CHECK(run(L, R"(local function ran() error("metamethod ran") end assert(lg.set_window_rules(setmetatable({}, { __index = ran, __len = ran }))))"));
    CHECK(run(L, "assert(lg.set_window_rules{ chrome }) assert(lg.set_window_rules{})"));
    CHECK(fake.rules.empty()); // the empty one takes them all away
    fake.answer = Result::unavailable;
    CHECK(run(L, "local ok, m = lg.set_window_rules{ chrome } assert(ok == nil and m:find('unavailable'))"));
    CHECK(run(L, "local ok, m = lg.configure{ enabled = true } assert(ok == nil and m:find('unavailable'))"));
    lua_close(L);
    return report("lua");
}
