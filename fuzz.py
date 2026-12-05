#!/usr/bin/env python3
# fuzz.py - берёт обычный config.ini, случайно его портит и скармливает загрузчику.
# запуск: python3 fuzz.py <программа-обёртка> [сколько раз=20000] [config.ini]
# те файлы, на которых программа упала или зависла, сохраняются в папку crashes/
import os, random, subprocess, sys

prog  = sys.argv[1]
count = int(sys.argv[2]) if len(sys.argv) > 2 else 20000
seed  = open(sys.argv[3], "rb").read() if len(sys.argv) > 3 else open("config.ini", "rb").read()
os.makedirs("crashes", exist_ok=True)
random.seed(1)                                   # чтобы прогон можно было повторить

weird = [b"A" * 17, b"A" * 300, b"-1", b"0", b"99999999999999999999", b"2147483648",
         b"%s%s%s%n", b"\x00", b"\xff\xfe", b"=", b"\n", b"#", b"   ", b"\r\n"]

def mutate(d):
    d = bytearray(d)
    for _ in range(random.randint(1, 5)):        # несколько порч подряд
        k = random.randint(0, 6)
        pos = random.randint(0, max(0, len(d) - 1))
        if k == 0 and d:    d[pos] ^= 1 << random.randint(0, 7)              # перевернули бит
        elif k == 1 and d:  d[pos] = random.randint(0, 255)                  # заменили байт
        elif k == 2:        d[pos:pos] = bytes(random.randint(0, 255) for _ in range(random.randint(1, 20)))  # вставили мусор
        elif k == 3 and d:  del d[pos:pos + random.randint(1, 30)]           # выкинули кусок
        elif k == 4:        d[pos:pos] = random.choice(weird)                # вставили что-нибудь подлое
        elif k == 5 and d:  d[:] = d[:pos]                                   # обрезали
        elif k == 6 and d:  d[pos:pos] = d[pos:pos + random.randint(1, 60)]  # продублировали кусок
    return bytes(d)

bad = 0
for i in range(count):
    data = mutate(seed)
    with open("fuzz_in.ini", "wb") as f:
        f.write(data)
    try:
        r = subprocess.run([prog, "fuzz_in.ini"], capture_output=True, timeout=5)
        rc = r.returncode
    except subprocess.TimeoutExpired:
        rc = "timeout"
    if rc != 0:
        bad += 1
        name = "crashes/crash_%04d.ini" % bad
        open(name, "wb").write(data)
        print("упало (код %s) -> %s" % (rc, name))
        if bad >= 20:
            break
    if (i + 1) % 5000 == 0:
        print("прогнано %d, падений %d" % (i + 1, bad))
print("итого прогнано %d, падений %d" % (i + 1, bad))
