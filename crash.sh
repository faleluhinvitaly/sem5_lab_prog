#!/bin/sh
# задание "падение": роняем программу, берём core-файл, смотрим в gdb где упало
# запуск: sudo sh crash.sh [iface=имя_карты]   (остальные машины запускать не надо)
[ "$(id -u)" = 0 ] || { echo "нужен sudo"; exit 1; }
cd "$(dirname "$0")" || exit 1
rm -f core
# core-файл должен лечь в текущую папку под именем core
[ "$(cat /proc/sys/kernel/core_pattern)" = core ] || { echo "ставлю core_pattern=core (было: $(cat /proc/sys/kernel/core_pattern))"; sysctl -w kernel.core_pattern=core >/dev/null; }
ulimit -c unlimited
sh run.sh 0 crash_at=100 "$@"
# та же программа, которую запускал run.sh: собранная ./node, а если её нет - готовая под процессор
if [ -x ./node ]; then BIN=./node
else case "$(uname -m)" in aarch64|arm64) BIN=./node.aarch64 ;; armv7l|armv8l) BIN=./node.armv7 ;; *) BIN=./node.x86_64 ;; esac; fi
echo "--- упало. core-файл: $(ls core 2>/dev/null)"
command -v gdb >/dev/null 2>&1 && gdb -batch -ex bt "$BIN" core 2>&1 | grep '^#' || echo "gdb не найден: sudo apt install gdb, потом gdb $BIN core, команда bt"
