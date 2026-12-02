#!/bin/bash
set -euo pipefail
CDPATH= cd -- "$(dirname -- "$0")/test-copy"
if [[ ../build/ArbreAlpha.dll -nt dinput8.dll || ../assets/skill-icons-v2.bmp -nt assets/skill-icons-v2.bmp ]]; then
    ../prepare-test.sh
fi
exec 9> .verrou
flock -n 9 || { printf '%s\n' 'The test copy is already running.' >&2; exit 1; }
export WINEPREFIX="$PWD/.wine"
export WINEDLLOVERRIDES='dinput8=n,b;mscoree,mshtml='
export WINEDEBUG=${WINEDEBUG:--all,err+seh,+debugstr}
mkdir -p journaux
journal=$(mktemp 'journaux/session-XXXXXX.log')
printf 'Journal de test dans %s/%s\n' "$PWD" "$journal"
status=0
wine ./Cube.exe 2>&1 | tee "$journal" || status=$?
printf 'Code de sortie de Wine %d\n' "$status" | tee -a "$journal"
exit "$status"
