#!/bin/sh
# запуск: sudo sh run.sh <номер машины> [параметр=значение ...]
# пример: sudo sh run.sh 1 iface=enp3s0
# главная машина 0 запускается последней
ID="$1"
[ -n "$ID" ] || { echo "пример: sudo sh run.sh 1"; exit 1; }
[ "$(id -u)" = 0 ] || { echo "нужен sudo"; exit 1; }
shift
cd "$(dirname "$0")" || exit 1
case "$(uname -m)" in
    aarch64|arm64) BIN=./node.aarch64 ;;
    armv7l|armv8l) BIN=./node.armv7 ;;
    x86_64)        BIN=./node.x86_64 ;;
    *)             BIN="" ;;
esac
if [ -n "$BIN" ] && [ -f "$BIN" ]; then chmod +x "$BIN"
elif [ -x ./node ]; then BIN=./node
else echo "нет готовой программы, соберите: make node"; exit 1; fi
if [ -z "$NORT" ] && command -v chrt >/dev/null 2>&1 && chrt -f 80 true 2>/dev/null; then
    exec chrt -f 80 "$BIN" config.ini machine="$ID" "$@"
fi
exec "$BIN" config.ini machine="$ID" "$@"
