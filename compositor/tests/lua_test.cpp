#include "../lua_config.hpp"
#include "check.hpp"

#include <lua.hpp>

using namespace lumen::glass;

namespace {
struct Fake {
    OptionsV1 options;
    Palette palette;
    bool attribution = true, adaptive = true;
    int configured = 0, painted = 0;
    Result answer = Result::ok;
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
                                   {"ready", &lua::ready}, {"stats", &lua::stats}}) {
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
    CHECK(run(L, "no(lg.configure{ enabled = true }) no(lg.set_palette(good)) assert(lg.ready() == false) assert(next(lg.stats()) == nil)"));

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
    luaHost.stats = [](void*, Stats& s) { s.push_back({"d1", {Stat::Kind::integer, 7, {}}}); s.push_back({"mode", {Stat::Kind::text, 0, "dark"}}); s.push_back({"enabled", {Stat::Kind::boolean, 1, {}}}); };

    CHECK(run(L, "assert(lg.configure{ enabled = true, budget_mib = 16, attribution = false, adaptive = false, palette = good })"));
    CHECK(fake.options.enabled == 1 && fake.options.budgetMiB == 16 && !fake.attribution && !fake.adaptive && fake.painted == 1);
    CHECK(fake.palette.revision == "42" && !fake.palette.isLight && fake.palette.dark.guard == 0.086F && fake.palette.light.sigma[1] == 0.017F);
    CHECK(run(L, "assert(lg.configure{}) assert(lg.ready()) local s = lg.stats() assert(s.d1 == 7 and s.mode == 'dark' and s.enabled == true)"));
    CHECK(fake.options.enabled == 0 && fake.options.budgetMiB == 32 && fake.attribution && fake.adaptive); // adaptive unless told otherwise
    const int configured = fake.configured, painted = fake.painted;
    CHECK(run(L, R"(
        no(lg.configure()) no(lg.configure(1)) no(lg.configure({}, {}))
        no(lg.configure{ enabeld = true }) no(lg.configure{ enabled = 1 }) no(lg.configure{ adaptive = 1 }) no(lg.configure{ [1] = true })
        for _, v in ipairs{ 0, 33, 1.5, -1, math.maxinteger, "16" } do no(lg.configure{ budget_mib = v }) end
        no(lg.configure{ enabled = true, palette = with(good, "revision", 42) })
        for _, v in ipairs{ "#12345", "red", 5, {} } do no(lg.set_palette(with(good, "light", with(light, "rim", v)))) end
        for _, v in ipairs{ { 1, 2 }, { .1, .1, 0/0 }, { .1, .1, "x" }, 3 } do no(lg.set_palette(with(good, "dark", with(dark, "sigma", v)))) end
        for _, v in ipairs{ 0, .95, 1/0, 0/0, "x" } do no(lg.set_palette(with(good, "light", with(light, "guard", v)))) end
        no(lg.set_palette(with(good, "mode", "dim"))) no(lg.set_palette(with(good, "light", nil))) no(lg.set_palette()) no(lg.set_palette(with(good, "revision", "")))
        no(lg.set_palette(with(good, "revision", ("9"):rep(65))))
        no(lg.set_palette(setmetatable({}, { __index = function() error("metamethod ran") end })))
    )"));
    CHECK(fake.configured == configured && fake.painted == painted); // nothing half applied
    fake.answer = Result::unavailable;
    CHECK(run(L, "local ok, m = lg.configure{ enabled = true } assert(ok == nil and m:find('unavailable'))"));
    lua_close(L);
    return report("lua");
}
