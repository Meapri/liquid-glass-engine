#!/bin/sh
# install-firefox.sh [--dry-run] [--uninstall] [PROFILE]
#
# Puts the Liquid Glass style into a Firefox profile. Without PROFILE it takes the default one of this user.
# Run it as often as you like: what it writes stands between two marks, and only that is replaced. Your own
# userChrome.css and user.js stay as they are around it. A file is saved once as NAME.before-liquid-glass
# before its first change. --uninstall takes the blocks out again. Firefox reads both files when it starts.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=${MOZ_CONFIG_ROOT:-${XDG_CONFIG_HOME:-$HOME/.config}/mozilla/firefox}
[ -d "$root" ] || root=$HOME/.mozilla/firefox
dry= remove= profile=
die() { printf 'install-firefox: %s\n' "$1" >&2; exit 1; }

while [ $# -gt 0 ]; do
    case $1 in
        --dry-run) dry=1 ;;
        --uninstall) remove=1 ;;
        -h | --help) sed -n '2,8s/^# \{0,1\}//p' "$0"; exit 0 ;;
        -*) die "unknown option $1" ;;
        *) [ -z "$profile" ] || die "one profile at a time"; profile=$1 ;;
    esac
    shift
done

# The profile Firefox starts with: installs.ini names it, profiles.ini is the older way.
if [ -z "$profile" ]; then
    name=
    [ ! -f "$root/installs.ini" ] || name=$(sed -n 's/^Default=//p' "$root/installs.ini" | head -n 1)
    if [ -z "$name" ] && [ -f "$root/profiles.ini" ]; then
        name=$(awk -F= '/^\[/ { path = "" } $1 == "Path" { path = $2 } $1 == "Default" && $2 == 1 && path { print path; exit }' "$root/profiles.ini")
    fi
    [ -n "$name" ] || die "no default profile below $root, name one"
    case $name in /*) profile=$name ;; *) profile=$root/$name ;; esac
fi
[ -d "$profile" ] || die "no such profile: $profile"
[ -f "$profile/prefs.js" ] || [ -f "$profile/times.json" ] || [ -f "$profile/user.js" ] || die "this is no Firefox profile: $profile"
for f in userChrome.css user-glass.js; do [ -r "$here/$f" ] || die "missing: $here/$f"; done

work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; trap 'exit 1' HUP INT TERM

# put TARGET SOURCE OPEN CLOSE    the block of SOURCE between the lines OPEN and CLOSE, at the end of TARGET
put() {
    target=$1 source=$2 open=$3 close=$4
    # Through a link to the file it means, so a dotfiles repository keeps its link.
    [ ! -L "$target" ] || target=$(readlink -f -- "$target") || die "broken link: $1"
    [ -f "$target" ] || { [ -z "$remove" ] || return 0; : > "$work/old"; }
    [ ! -f "$target" ] || cat -- "$target" > "$work/old"
    awk -v open="$open" -v close_="$close" '
        $0 == open { if (inside) exit 1; inside = 1; next }
        $0 == close_ { if (!inside) exit 1; inside = 0; next }
        !inside { line[++n] = $0 }
        END { if (inside) exit 1; while (n && line[n] == "") n--; for (i = 1; i <= n; i++) print line[i] }
    ' "$work/old" > "$work/new" || die "$target: the liquid glass marks do not match, repair it by hand"
    if [ -z "$remove" ]; then
        [ ! -s "$work/new" ] || printf '\n' >> "$work/new"
        { printf '%s\n' "$open"; cat -- "$source"; printf '%s\n' "$close"; } >> "$work/new"
    fi
    if cmp -s "$work/old" "$work/new" && [ -f "$target" ]; then printf 'unchanged  %s\n' "$target"; return 0; fi
    if [ -n "$dry" ]; then printf 'would write %s\n' "$target"; diff -u "$work/old" "$work/new" | sed 1,2d || :; return 0; fi
    mkdir -p -- "$(dirname -- "$target")"
    [ ! -s "$work/old" ] || [ -e "$target.before-liquid-glass" ] || cp -p -- "$target" "$target.before-liquid-glass"
    if [ -n "$remove" ] && [ ! -s "$work/new" ]; then rm -f -- "$target"; printf 'removed    %s\n' "$target"; return 0; fi
    # Whole or not at all: written beside the target, then moved over it.
    next=$(mktemp "$target.XXXXXX")
    if [ -f "$target" ]; then chmod --reference="$target" "$next"; else chmod 644 "$next"; fi
    cat "$work/new" > "$next" && mv -f -- "$next" "$target"
    printf 'written    %s\n' "$target"
}

put "$profile/chrome/userChrome.css" "$here/userChrome.css" '/* >>> liquid-glass >>> */' '/* <<< liquid-glass <<< */'
put "$profile/user.js" "$here/user-glass.js" '// >>> liquid-glass >>>' '// <<< liquid-glass <<<'

[ -n "$dry" ] || printf 'Restart Firefox. The glass itself is the "alpha" rule in lumenglass.lua, see README.md.\n'
[ -z "$remove" ] || printf 'Settings that user.js made once stay in prefs.js: reset them in about:config if you want.\n'
