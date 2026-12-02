#!/bin/sh
set -eu
CDPATH= cd -- "$(dirname -- "$0")"

wine_inc=${WINE_INCLUDE_DIR:-/usr/include/wine}
wine_lib=${WINE_PE32_LIB_DIR:-/usr/lib/wine/i386-windows}
mkdir -p build

clang --target=i686-pc-windows-msvc -isystem "$wine_inc/windows" \
    -isystem "$wine_inc/msvcrt" -std=c17 -O2 -Wall -Wextra -Werror \
    -ffreestanding -fno-stack-protector -msse2 -c skill-tree.c -o build/skill-tree.obj
lld-link /dll /nodefaultlib /safeseh:no /subsystem:windows /entry:DllMain@12 \
    /export:DirectInput8Create=_DirectInput8Create@20 \
    /out:build/ArbreAlpha.dll /implib:build/ArbreAlpha.lib build/skill-tree.obj \
    "$wine_lib/libkernel32.a" "$wine_lib/libuser32.a" "$wine_lib/libgdi32.a" \
    "$wine_lib/libmsvcrt.a"
