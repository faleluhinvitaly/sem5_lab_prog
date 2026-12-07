#!/bin/sh
# Сборка PDF из Markdown-документа PMI.md с помощью pandoc
# Использование: sh build_pdf.sh [входной.md] [выходной.pdf]
# Требуемые пакеты (Ubuntu/Debian):
#   sudo apt install -y pandoc texlive-xetex texlive-lang-cyrillic fonts-dejavu

set -e

IN="${1:-PMI.md}"
OUT="${2:-PMI.pdf}"

if ! command -v pandoc >/dev/null 2>&1; then
    echo "Ошибка: pandoc не найден. Установите: sudo apt install -y pandoc texlive-xetex texlive-lang-cyrillic fonts-dejavu"
    exit 1
fi

if command -v xelatex >/dev/null 2>&1; then
    pandoc "$IN" -o "$OUT" \
        --pdf-engine=xelatex \
        --toc \
        --toc-depth=2 \
        -V mainfont="DejaVu Serif" \
        -V sansfont="DejaVu Sans" \
        -V monofont="DejaVu Sans Mono" \
        -V colorlinks=true \
        -V linkcolor=blue \
        -V urlcolor=blue
elif command -v lualatex >/dev/null 2>&1; then
    pandoc "$IN" -o "$OUT" \
        --pdf-engine=lualatex \
        --toc \
        --toc-depth=2 \
        -V mainfont="DejaVu Serif" \
        -V sansfont="DejaVu Sans" \
        -V monofont="DejaVu Sans Mono"
elif command -v weasyprint >/dev/null 2>&1; then
    pandoc "$IN" -o "$OUT" --pdf-engine=weasyprint --toc --toc-depth=2
else
    echo "Ошибка: не найден PDF-движок (xelatex, lualatex или weasyprint)."
    echo "Установите: sudo apt install -y texlive-xetex texlive-lang-cyrillic fonts-dejavu"
    exit 1
fi

echo "Готово: $OUT"
