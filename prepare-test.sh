#!/bin/sh
set -eu
mod_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
game_dir=${1:-"$mod_dir/.."}

test -r "$mod_dir/build/ArbreAlpha.dll" || { printf '%s\n' 'Run build.sh before preparing the test copy.' >&2; exit 1; }
test_dir="$mod_dir/test-copy"
mkdir -p "$test_dir/Save"
exec 9>"$test_dir/.launch.lock"
flock -n 9 || { printf '%s\n' 'Close the test game before preparing the copy.' >&2; exit 1; }
verify_cube() {
    printf '%s\n' '84a7a132a84d4282338e7ea45a1940d32066d64e39cbafed8f2418d5a6dc30bf  Cube.exe' | sha256sum -c -
}

if [ "$#" -gt 0 ] || [ ! -f "$test_dir/Cube.exe" ]; then
    (
        CDPATH= cd -- "$game_dir"
        verify_cube
        cp -n --reflink=auto FreeImage.dll XAudio2_8.dll msvcp110.dll msvcr110.dll vccorlib110.dll zlib1.dll \
            ./*.plx ./*.bmp ./*.dat ./*.db "$test_dir/"
        if [ -f options.cfg ]; then cp -n -- options.cfg "$test_dir/"; fi
        cp -n --reflink=auto Cube.exe "$test_dir/"
    )
fi
mkdir -p "$test_dir/assets"
rm -f -- "$test_dir/assets/skill-icons-v2.bmp"
cp -- "$mod_dir/assets/skill-icons-pixel.bmp" "$test_dir/assets/skill-icons-pixel.bmp"
(cd "$test_dir" && verify_cube)
python3 "$mod_dir/test-characters.py" "$test_dir/Save"
staged=$(mktemp "$test_dir/dinput8.dll.XXXXXX")
trap 'rm -f -- "$staged"' EXIT
cp -- "$mod_dir/build/ArbreAlpha.dll" "$staged"
mv -f -- "$staged" "$test_dir/dinput8.dll"
