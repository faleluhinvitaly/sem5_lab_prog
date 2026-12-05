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

if [ -z "$NORT" ] && command -v chrt >/dev/null 2>&1 && chrt -f 80 true 2>/dev/null; then
    exec chrt -f 80 "$BIN" config.ini machine="$ID" "$@"
fi
exec "$BIN" config.ini machine="$ID" "$@"
