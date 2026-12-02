#!/bin/bash
set -euo pipefail
CDPATH= cd -- "$(dirname -- "$0")/test-copy"
if [[ ../build/ArbreAlpha.dll -nt dinput8.dll || ../assets/skill-icons-pixel.bmp -nt assets/skill-icons-pixel.bmp ]]; then
    ../prepare-test.sh
fi
exec 9> .launch.lock
flock -n 9 || { printf '%s\n' 'The test copy is already running.' >&2; exit 1; }
export WINEPREFIX="$PWD/.wine"
export WINEDLLOVERRIDES='dinput8=n,b;mscoree,mshtml='
export WINEDEBUG=${WINEDEBUG:--all,err+seh,+debugstr}
mkdir -p logs
log_file=$(mktemp 'logs/session-XXXXXX.log')
printf 'Test log: %s/%s\n' "$PWD" "$log_file"
status=0
wine ./Cube.exe 2>&1 | tee "$log_file" || status=$?
printf 'Wine exit code %d\n' "$status" | tee -a "$log_file"
exit "$status"
