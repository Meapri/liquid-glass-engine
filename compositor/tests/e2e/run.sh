#!/usr/bin/env bash
# run.sh OUTDIR SCENE 
bash "$(dirname "$0")/sandbox.sh" "$1" "$2" 2>&1 | grep -v '^dbus-daemon'
exit "${PIPESTATUS[0]}"
