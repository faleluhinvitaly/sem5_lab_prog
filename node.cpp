// node.cpp - основная программа: цикл обмена и замер времени. Всё сетевое лежит в api.cpp.
// Запуск: sudo ./node [config.ini] [параметр=значение ...]
// Пример: sudo ./node config.ini machine=1

#include "api.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <vector>
#include <algorithm>

static void on_int(int) { g_stop = 1; }

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "config.ini";
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("sudo %s [config.ini] [параметр=значение ...]\nпараметры: nodes machines machine iface cycles size slot_us window_us crash_at\n", argv[0]);
        return 0;
    }

    Config cfg; char err[160];
    cfg_default(&cfg);
    if (cfg_load(path, &cfg, err, sizeof err)) { printf("конфиг %s: %s\n", path, err); return 1; }
    for (int i = 2; i < argc; i++) {                        // параметры из командной строки перебивают файл
        char *eq = strchr(argv[i], '=');
        if (!eq) { printf("ожидал параметр=значение, а тут: %s\n", argv[i]); return 1; }
        *eq = 0;
        if (cfg_set(&cfg, argv[i], eq + 1, err, sizeof err)) { printf("%s\n", err); return 1; }
    }
    if (cfg_check(&cfg, err, sizeof err)) { printf("конфиг: %s\n", err); return 1; }

    const int V = cfg.nodes, M = cfg.machines, me = cfg.machine;
    const int P = V / M;                                    // сколько узлов у меня
    const int R = V - P;                                    // сколько пакетов ждать от остальных
    const int half = cfg.size / 2;
    const uint64_t slot_ns = cfg.slot_us * 1000ull, period_ns = 1000000ull, hard_ns = 20000000ull;

    signal(SIGINT, on_int);
    Net net;
    if (net_init(&net, &cfg)) return 1;

    std::vector<uint16_t> out(half), inbox(V * half);
    for (int i = 0; i < half; i++) out[i] = i;              // данные: просто числа по порядку

    std::vector<double> ex;
    long lost = 0, last = -1;
    char fname[32]; snprintf(fname, sizeof fname, "timer-m%d.csv", me);
    FILE *f = fopen(fname, "w");
    if (f) fprintf(f, "cycle,exchange_us,complete\n");

    printf("машина %d из %d%s, узлов %d, мои:", me, M, me == 0 ? " (главная)" : "", V);
    for (int j = 0; j < P; j++) printf(" %d", me + M * j);
    printf("; карта %s, пакет %d Б, слот %ld мкс\n", cfg.iface, cfg.size, cfg.slot_us);
    uint64_t next = now_ns() + 500000000ull;                // главной даём полсекунды проснуться

    for (long c = 0; !g_stop; c++) {
        uint32_t cyc, got = 0; int have = 0;
        uint64_t t_sync;
        Frame fr;

        if (me == 0) {
            // главная: пакет узла 0 и есть "старт", ему слот 0, уйдёт первым
            if (c >= cfg.cycles) break;
            busy_until(next); next += period_ns;
            if (next < now_ns()) next = now_ns() + period_ns;
            cyc = c;
            t_sync = now_ns();
        } else {
            // остальные ждут пакет узла 0, по нему заводят таймер
            for (;;) {
                if (!net_recv(&net, (1u << FR_DATA) | (1u << FR_STOP), 0, &fr) || fr.type == FR_STOP) { g_stop = 1; break; }
                if (fr.id == 0 && (long)fr.cycle > last) break;
            }
            if (g_stop) break;
            t_sync = now_ns();
            cyc = fr.cycle; last = cyc;
            got |= 1u; have++;                              // он тоже считается принятым
            memcpy(&inbox[0], fr.data, std::min(fr.len, cfg.size));
        }

        // шлём свои пакеты, каждый в своё время
        for (int j = 0; j < P; j++) {
            int v = me + M * j;
            busy_until(t_sync + (uint64_t)v * slot_ns);
            net_send(&net, FR_DATA, v, cyc, (const uint8_t *)out.data(), cfg.size);
        }

        // ждём остальных
        uint64_t hard = t_sync + hard_ns;
        while (have < R && net_recv(&net, 1u << FR_DATA, hard, &fr)) {
            if (fr.cycle != cyc || fr.id >= V) continue;
            if ((got >> fr.id) & 1) continue;
            got |= 1u << fr.id; have++;
            memcpy(&inbox[fr.id * half], fr.data, std::min(fr.len, cfg.size));
        }
        uint64_t t_end = now_ns();                          // обмен всё
        bool ok = (have == R);
        double ex_us = (t_end - t_sync) / 1000.0;

        // обработка: прибавили единичку. после обмена, время не меряем
        for (int v = 0; v < V; v++)
            if ((got >> v) & 1)
                for (int i = 0; i < half; i++) inbox[v * half + i]++;

        if (f) fprintf(f, "%ld,%.2f,%d\n", (long)cyc, ex_us, ok);
        if (c >= 10) { if (ok) ex.push_back(ex_us); else lost++; }   // первые 10 циклов не считаем, машины ещё просыпаются
    }

    if (me == 0 && !g_stop) {
        busy_until(now_ns() + 2000000ull);
        net_send(&net, FR_STOP, 0, 0, nullptr, 0); net_send(&net, FR_STOP, 0, 0, nullptr, 0);
    }
    if (f) fclose(f);

    long total = (long)ex.size() + lost;
    if (total > 0) {
        printf("\n=== ОБМЕН: %d пакетов по %d Б, машин %d, циклов %ld ===\n", V, cfg.size, M, total);
        if (!ex.empty()) {
            std::vector<double> s = ex; std::sort(s.begin(), s.end());
            double sum = 0; for (double x : ex) sum += x;
            long over = 0; for (double x : ex) if (x > (double)cfg.window_us) over++;
            printf("время обмена, мкс: min=%.1f  avg=%.1f  max=%.1f  p99=%.1f\n",
                   s.front(), sum / ex.size(), s.back(), s[(size_t)(0.99 * (s.size() - 1))]);
            printf("уложилось в %ld мкс: %ld из %ld циклов\n", cfg.window_us, (long)ex.size() - over, total);
        }
        printf("потеряно (не дождались за 20 мс): %ld\nCSV: %s\n", lost, fname);
        if (me == 0) printf("(главная цифра у машины 0, у остальных таймер стартует чуть позже)\n");
    }
    net_close(&net);
    return 0;
}
