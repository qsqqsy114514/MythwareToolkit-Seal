#!/bin/bash
# ============================================================================
#  极域工具包 V1.3.2 海豹魔改版 · 注入 DLL 构建脚本（32 位）
#  目标进程 StudentMain.exe 是 32 位，故所有 DLL 必须 32 位。
#  用法： bash dll/build.sh
#  说明：切到 dll 目录后用相对路径编译，避免 MinGW 工具链不认中文绝对路径。
# ============================================================================
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
cd "$HERE"

CXX=i686-w64-mingw32-g++
CC=i686-w64-mingw32-gcc
OBJ=obj
RES=../res
mkdir -p "$OBJ" "$RES"

MHINC=minhook/include
MHSRC=minhook/src
SRCDIR=src

COMMON_FLAGS="-Os -fno-exceptions -fno-rtti -D_UNICODE -DUNICODE"

echo "[1/2] 编译 MinHook (32-bit objects)..."
OBJS=""
for c in buffer hook trampoline; do
    $CC -c -O2 -I"$MHINC" -I"$MHSRC" "$MHSRC/$c.c" -o "$OBJ/mh_$c.o"
    OBJS="$OBJS $OBJ/mh_$c.o"
done
$CC -c -O2 -I"$MHINC" -I"$MHSRC" "$MHSRC/hde/hde32.c" -o "$OBJ/mh_hde32.o"
OBJS="$OBJS $OBJ/mh_hde32.o"
echo "    MinHook OK"

echo "[2/2] 编译 7 个 DLL..."
for name in InputGuard ProcAlert UnlockInput BlockKill BroadcastCtrl HideCapture BlockCreateProc; do
    echo "    -> $name.dll"
    $CXX -shared $COMMON_FLAGS \
        -I"$SRCDIR" -I"$MHINC" \
        "$SRCDIR/$name.cpp" $OBJS \
        -o "$RES/$name.dll" -static -lstdc++ \
        -lgdi32 -luser32 -lkernel32 -lshell32 -ladvapi32
done

echo "=== 完成，产物在 res/ ==="
ls -lh "$RES"/*.dll
