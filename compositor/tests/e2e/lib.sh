# Sourced by the scenes. Two clients behind FIFOs, stats as JSON-ish lines.
O=/tmp/out; pass=0; fail=0
start() { # name args...
    local n=$1; shift; mkfifo /tmp/$n.in; /tmp/client "$@" < /tmp/$n.in > $O/$n.log 2>&1 & eval "pid_$n=$!"; eval "exec {fd_$n}>/tmp/$n.in"; sleep .7
}
say() { local v=fd_$1; echo "$2" >&${!v}; sleep "${3:-.25}"; }
events() { tail -n "${2:-1}" $O/$1.log | tr '\n' ';'; }
snap() { # all stats into the array S
    declare -gA S=(); local k v
    while IFS='=' read -r k v; do S[$k]=$v; done < <(hyprctl repl 'local t = {} for k, v in pairs(hl.plugin.lumen_glass.stats()) do t[#t+1] = k .. "=" .. tostring(v) end return table.concat(t, "\n")' | tr -d '"' | sed 's/\\n/\n/g')
}
delta() { # runs "$@" between two snapshots, prints and stores the change
    snap; local -A before; local k; for k in "${!S[@]}"; do before[$k]=${S[$k]}; done
    "$@"; snap; declare -gA D=(); for k in d1 d2 finish finish_pixels cache_hits cache_misses frames frames_requested plates coverage_failures fill_failures gl_errors allocations evictions damage_unknown damage_own light_turns; do D[$k]=$(( ${S[$k]:-0} - ${before[$k]:-0} )); done
    echo "    d1=${D[d1]} d2=${D[d2]} finish=${D[finish]} hits=${D[cache_hits]} misses=${D[cache_misses]} frames=${D[frames]} requested=${D[frames_requested]} plates=${D[plates]} failures=$(( D[coverage_failures] + D[fill_failures] + D[gl_errors] )) unknown=${D[damage_unknown]} own=${D[damage_own]}"
}
expect() { if (( $2 )); then echo "  ok    $1"; pass=$((pass+1)); else echo "  FAIL  $1   ($2)"; fail=$((fail+1)); fi; }
expect_event() { # polls: on a busy machine an event may come later than `say` waits
    local i; for i in $(seq 40); do tail -n "${4:-1}" $O/$1.log | grep -q "$2" && break; sleep .05; done
    if tail -n "${4:-1}" $O/$1.log | grep -q "$2"; then echo "  ok    $3"; pass=$((pass+1)); else echo "  FAIL  $3   (got: $(events $1 3))"; fail=$((fail+1)); fi; }
shot() { grim -o "$(hyprctl monitors | sed -n 's/^Monitor \([^ ]*\).*/\1/p' | head -1)" $O/$1.png; }
cycle() { # four far repaints push earlier damage out of every swapchain buffer, each in a frame of its own
    local i k before; for i in 1 2 3 4; do
        snap; before=${S[frames]}; say back "damage 1000 700 40 40 0000f$i" .1
        for k in $(seq 20); do snap; (( ${S[frames]} > before )) && break; sleep .05; done
    done; sleep .1
}
finish() { echo "$pass passed, $fail failed"; exit $((fail > 0)); }
