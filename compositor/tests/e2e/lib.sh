# Sourced by the scenes. Two clients behind FIFOs, stats as JSON-ish lines.
O=/tmp/out; pass=0; fail=0
plugin=$HOME$(sed -n 's/^local PLUGIN .*"\(.*\)"/\1/p' ~/.config/hypr/config/lumenglass.lua) # Hyprland knows it by the very path in the config
start() { # name args...
    local n=$1; shift; mkfifo /tmp/$n.in; /tmp/client "$@" < /tmp/$n.in > $O/$n.log 2>&1 & eval "pid_$n=$!"; eval "exec {fd_$n}>/tmp/$n.in"; sleep .7
}
say() { local v=fd_$1; echo "$2" >&${!v}; sleep "${3:-.25}"; }
spoken() { grep -v "^tone " $O/$1.log | tail -n "${2:-1}"; } # tones come whenever the GPU has measured, see tones()
events() { spoken $1 "${2:-1}" | tr '\n' ';'; }
tones() { grep "^tone " $O/$1.log; }
snap() { # all stats into the array S
    declare -gA S=(); local k v
    while IFS='=' read -r k v; do S[$k]=$v; done < <(hyprctl repl 'local t = {} for k, v in pairs(hl.plugin.lumen_glass.stats()) do t[#t+1] = k .. "=" .. tostring(v) end return table.concat(t, "\n")' | tr -d '"' | sed 's/\\n/\n/g')
}
delta() { # runs "$@" between two snapshots, prints and stores the change
    snap; local -A before; local k; for k in "${!S[@]}"; do before[$k]=${S[$k]}; done
    "$@"; snap; declare -gA D=(); for k in d1 d2 finish finish_pixels cache_hits cache_misses frames frames_requested plates coverage_failures fill_failures gl_errors allocations evictions damage_unknown damage_own light_turns luma_reads adaptive_flips looked_ahead wakeups; do D[$k]=$(( ${S[$k]:-0} - ${before[$k]:-0} )); done
    echo "    d1=${D[d1]} d2=${D[d2]} finish=${D[finish]} hits=${D[cache_hits]} misses=${D[cache_misses]} frames=${D[frames]} requested=${D[frames_requested]} plates=${D[plates]} failures=$(( D[coverage_failures] + D[fill_failures] + D[gl_errors] )) unknown=${D[damage_unknown]} own=${D[damage_own]} luma=${D[luma_reads]} flips=${D[adaptive_flips]} wakeups=${D[wakeups]}"
}
expect() { if (( $2 )); then echo "  ok    $1"; pass=$((pass+1)); else echo "  FAIL  $1   ($2)"; fail=$((fail+1)); fi; }
expect_event() { # polls: on a busy machine an event may come later than `say` waits
    local i; for i in $(seq 40); do spoken $1 "${4:-1}" | grep -q "$2" && break; sleep .05; done
    if spoken $1 "${4:-1}" | grep -q "$2"; then echo "  ok    $3"; pass=$((pass+1)); else echo "  FAIL  $3   (got: $(events $1 3))"; fail=$((fail+1)); fi; }
shot() { grim -o "$(hyprctl monitors | sed -n 's/^Monitor \([^ ]*\).*/\1/p' | head -1)" $O/$1.png; }
cycle() { # four far repaints push earlier damage out of every swapchain buffer, each in a frame of its own
    local i k before; for i in 1 2 3 4; do
        snap; before=${S[frames]}; say back "damage 1000 700 40 40 0000f$i" .1
        for k in $(seq 20); do snap; (( ${S[frames]} > before )) && break; sleep .05; done
    done; sleep .1
}
nobody() { hyprctl eval 'hl.plugin.lumen_glass.set_window_rules({ { match = "^nobody$", regions = { { edge = "top", size = 84 } } } })' >/dev/null; } # a rule no window matches
finish() { echo "$pass passed, $fail failed"; exit $((fail > 0)); }
