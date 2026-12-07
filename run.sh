#!/bin/sh
# запуск: sudo sh run.sh <номер машины> [параметр=значение ...]
# пример: sudo sh run.sh 1 iface=enp3s0
# пример: sudo sh run.sh 0 time=5m          (главная, гонять 5 минут)
# главная машина 0 запускается последней
ID="$1"
[ -n "$ID" ] || { echo "пример: sudo sh run.sh 1"; exit 1; }
[ "$(id -u)" = 0 ] || { echo "нужен sudo"; exit 1; }
shift
cd "$(dirname "$0")" || exit 1

# есть компилятор - собираем программу из исходников (make пересоберёт, только если исходники новее)
if command -v make >/dev/null 2>&1 && command -v g++ >/dev/null 2>&1; then
    make -s node >/dev/null || { echo "программа не собралась, ошибки выше"; exit 1; }
fi

if [ -x ./node ]; then BIN=./node
else
    case "$(uname -m)" in
        aarch64|arm64) BIN=./node.aarch64 ;;
        armv7l|armv8l) BIN=./node.armv7 ;;
        x86_64)        BIN=./node.x86_64 ;;
        *)             BIN="" ;;
    esac
    if [ -n "$BIN" ] && [ -f "$BIN" ]; then chmod +x "$BIN"
    else echo "нет готовой программы. Поставьте компилятор: sudo apt install -y build-essential - и запустите снова"; exit 1; fi
fi

# старая версия не знает новых параметров (time, cpu, гистограмма) - не даём запустить её по ошибке
ver_ok() { "$1" --version 2>/dev/null | grep -q 'v2'; }
if [ "$BIN" = ./node ] && ! ver_ok ./node && command -v make >/dev/null 2>&1 && command -v g++ >/dev/null 2>&1; then
    make -s -B node >/dev/null || { echo "программа не собралась, ошибки выше"; exit 1; }   # -B: собрать заново в любом случае
fi
ver_ok "$BIN" || {
    echo "$BIN - старая версия программы. Поставьте компилятор: sudo apt install -y build-essential - и запустите снова"; exit 1; }

# Определяем сетевую карту (из аргументов iface=... или из config.ini)
IFACE=""
for arg in "$@"; do
    case "$arg" in
        iface=*) IFACE="${arg#iface=}" ;;
    esac
done
if [ -z "$IFACE" ] && [ -f config.ini ]; then
    IFACE=$(awk -F= '/^[[:space:]]*iface[[:space:]]*=/{gsub(/[[:space:]]|#.*$/, "", $2); print $2; exit}' config.ini)
fi
[ -n "$IFACE" ] || IFACE="eth0"

# Тюнинг системы для стабильных задержек < 200 мкс (ошибки игнорируем, если не поддерживается)
if command -v ethtool >/dev/null 2>&1; then
    ethtool -C "$IFACE" rx-usecs 0 tx-usecs 0 >/dev/null 2>&1 || true
fi
for gov in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
    [ -w "$gov" ] && echo performance > "$gov" 2>/dev/null || true
done

# Если в системе есть изолированное ядро (isolcpus), автоматически привязываемся к нему через taskset
TASKSET=""
if [ -r /sys/devices/system/cpu/isolated ]; then
    ISO_CPU=$(cat /sys/devices/system/cpu/isolated | tr -d '[:space:]' | awk -F'[, -]' '{print $1}')
    if [ -n "$ISO_CPU" ] && command -v taskset >/dev/null 2>&1; then
        TASKSET="taskset -c $ISO_CPU"
    fi
fi

LOOP=0
ARGS=""
for arg in "$@"; do
    case "$arg" in
        loop=1|loop=true) LOOP=1 ;;
        *) ARGS="$ARGS $arg" ;;
    esac
done

if [ "$LOOP" = 1 ]; then
    echo "Запуск в бесконечном цикле. Для полной остановки нажмите Ctrl+C."
    trap "exit 0" INT TERM
    while true; do
        if [ -z "$NORT" ] && command -v chrt >/dev/null 2>&1 && chrt -f 80 true 2>/dev/null; then
            sysctl -w kernel.sched_rt_runtime_us=-1 >/dev/null 2>&1 || true
            # shellcheck disable=SC2086
            $TASKSET chrt -f 80 "$BIN" config.ini machine="$ID" $ARGS
        else
            # shellcheck disable=SC2086
            $TASKSET "$BIN" config.ini machine="$ID" $ARGS
        fi
        echo "=== Перезапуск через 1 сек (Ctrl+C для выхода) ==="
        sleep 1
    done
else
    if [ -z "$NORT" ] && command -v chrt >/dev/null 2>&1 && chrt -f 80 true 2>/dev/null; then
        sysctl -w kernel.sched_rt_runtime_us=-1 >/dev/null 2>&1 || true
        exec $TASKSET chrt -f 80 "$BIN" config.ini machine="$ID" "$@"
    fi
    exec $TASKSET "$BIN" config.ini machine="$ID" "$@"
fi
