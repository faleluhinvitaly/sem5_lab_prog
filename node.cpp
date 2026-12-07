// node.cpp - основная программа: цикл обмена и замер времени. Всё сетевое лежит в api.cpp.
// Запуск: sudo ./node [config.ini] [параметр=значение ...]
// Пример: sudo ./node config.ini machine=1
// Пример: sudo ./node config.ini machine=0 time=5m      (главная, гонять 5 минут)
//
// Файлы с результатами (N - номер машины):
//   timer-mN.csv   время каждого круга
//   late-mN.csv    только круги, которые не уложились в window_us или потерялись, с подробностями
//   hist-mN.csv    гистограмма с шагом 1 мкс - для графика в Excel
//   report-mN.txt  итог: параметры, статистика, гистограмма (то же, что на экране)

#include "api.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cmath>
#include <csignal>
#include <ctime>
#include <sys/mman.h>
#include <vector>
#include <algorithm>

static void on_int(int) { g_stop = 1; }

// печать сразу в два места: на экран и в файл отчёта
static FILE *g_rep = nullptr;
static void say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt); vprintf(fmt, a); va_end(a);
    if (g_rep) { va_start(a, fmt); vfprintf(g_rep, fmt, a); va_end(a); }
}

// настенные часы, для людей: 2026-11-30 13:45:01.123. back_ns - "сколько наносекунд назад"
static void wall_clock(char *buf, size_t n, uint64_t back_ns = 0) {
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    int64_t t = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec - (int64_t)back_ns;
    ts.tv_sec = t / 1000000000LL; ts.tv_nsec = t % 1000000000LL;
    struct tm tm; localtime_r(&ts.tv_sec, &tm);
    size_t k = strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tm);
    snprintf(buf + k, n - k, ".%03ld", ts.tv_nsec / 1000000);
}

// 90 -> "90 с", 300 -> "5 мин", 7200 -> "2 ч"
static void dur_text(long s, char *buf, size_t n) {
    if (s % 3600 == 0)    snprintf(buf, n, "%ld ч", s / 3600);
    else if (s % 60 == 0) snprintf(buf, n, "%ld мин", s / 60);
    else                  snprintf(buf, n, "%ld с", s);
}

// Гистограмма: считаем, сколько кругов попало в каждую "корзинку" шириной 0.1 мкс.
// Сами времена не храним: за час это 3.6 млн чисел, а корзинок всегда 200 тысяч (1.6 МБ).
// К тому же растущий массив иногда переезжает в памяти, и это само по себе даёт задержку.
static const int FINE = 10;                    // корзинок на 1 мкс
static const int MAX_US = 20000;               // дольше 20 мс круг считается потерянным
struct Hist {
    std::vector<uint64_t> bin = std::vector<uint64_t>((size_t)MAX_US * FINE + 1, 0);
    uint64_t n = 0;
    double sum = 0, mn = 1e18, mx = 0;

    void add(double us) {
        long i = (long)(us * FINE);
        if (i < 0) i = 0;
        if (i >= (long)bin.size()) i = (long)bin.size() - 1;
        bin[i]++; n++; sum += us;
        if (us < mn) mn = us;
        if (us > mx) mx = us;
    }
    // сколько кругов попало в промежуток [a, b) мкс
    uint64_t count(double a, double b) const {
        long i0 = std::max(0L, (long)llround(a * FINE));
        long i1 = std::min((long)bin.size(), (long)llround(b * FINE));
        uint64_t k = 0;
        for (long i = i0; i < i1; i++) k += bin[i];
        return k;
    }
    // перцентиль: p = 0.99 -> время, быстрее которого прошли 99% кругов (точность 0.1 мкс)
    double pct(double p) const {
        uint64_t rank = (uint64_t)(p * (double)(n - 1)), cum = 0;
        for (size_t i = 0; i < bin.size(); i++) {
            cum += bin[i];
            if (cum > rank) return std::min(mx, std::max(mn, (double)i / FINE));
        }
        return mx;
    }
};

static void share(uint64_t k, uint64_t total, char *buf, size_t n) {
    double p = total ? 100.0 * k / total : 0;
    if (k == 0)         snprintf(buf, n, "0%%");
    else if (p < 0.01)  snprintf(buf, n, "<0.01%%");
    else                snprintf(buf, n, "%.2f%%", p);
}

// гистограмма на экран и в отчёт: ровные столбики до лимита, дальше - удваивающиеся до максимума
static void print_hist(const Hist &h, long lost, long window, int w) {
    if (h.n == 0) return;
    struct Row { double a, b; uint64_t k; };
    std::vector<Row> lin, tail;
    double lo = floor(h.mn / w) * w;
    double top = std::min((double)window, ceil((h.mx + 1e-9) / w) * w);
    for (double a = lo; a < top; a += w) {
        double b = std::min(a + w, (double)window);
        lin.push_back({a, b, h.count(a, b)});
    }
    if (h.mx > window)
        for (double a = window; a <= h.mx; a *= 2) tail.push_back({a, a * 2, h.count(a, a * 2)});

    uint64_t total = h.n + lost, kmax = 1;
    for (auto &r : lin)  kmax = std::max(kmax, r.k);
    for (auto &r : tail) kmax = std::max(kmax, r.k);

    auto row = [&](const Row &r) {
        char sh[16]; share(r.k, total, sh, sizeof sh);
        int len = r.k ? std::max(1, (int)lround(50.0 * r.k / kmax)) : 0;
        char bar[64]; memset(bar, '#', len); bar[len] = 0;
        say("  %6.0f - %-6.0f %10llu  %7s  %s\n", r.a, r.b, (unsigned long long)r.k, sh, bar);
    };

    say("\nГИСТОГРАММА времени обмена (кругов: %llu, столбик %d мкс)\n", (unsigned long long)total, w);
    say("      от - до, мкс        кругов     доля\n");
    for (auto &r : lin) row(r);
    say("  ---------------------- лимит %ld мкс ----------------------\n", window);
    if (tail.empty()) say("  дольше лимита не было ни одного круга\n");
    for (auto &r : tail) row(r);
    char sh[16]; share(lost, total, sh, sizeof sh);
    say("  потеряно (не дождались за 20 мс): %llu  %s\n", (unsigned long long)lost, sh);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "config.ini";
    if (argc > 1 && (!strcmp(argv[1], "-v") || !strcmp(argv[1], "--version"))) { printf("node v2\n"); return 0; }
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("sudo %s [config.ini] [параметр=значение ...]\n"
               "параметры: nodes machines machine iface cycles size slot_us window_us crash_at time cpu hist_us\n"
               "  time=60 / 90s / 5m / 1h  сколько гонять (0 = по cycles), нужно только главной\n"
               "  cpu=auto / номер / -1    к какому ядру привязать (-1 = не привязывать)\n"
               "  hist_us=10               ширина столбика гистограммы, мкс\n", argv[0]);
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
    const uint64_t SEC = 1000000000ull;

    signal(SIGINT, on_int);
    signal(SIGTERM, on_int);
    Net net;
    if (net_init(&net, &cfg)) return 1;

    // одно ядро: программа однопоточная, прибиваем её к одному ядру, чтобы Linux её не гонял
    int core = -1, ncpu = 0;
    if (cfg.cpu != CPU_NONE) {
        core = cpu_pin(cfg.cpu, &ncpu, err, sizeof err);
        if (core < 0) { printf("cpu: %s\n", err); return 1; }
    }

    std::vector<uint16_t> out(half), inbox(V * half);
    for (int i = 0; i < half; i++) out[i] = i;              // данные: просто числа по порядку
    const uint8_t *payload = (const uint8_t *)out.data();   // что шлём, в байтах
    std::vector<uint64_t> arr(V);                           // когда пришёл пакет каждого узла, нс от старта круга

    mlockall(MCL_CURRENT | MCL_FUTURE);                     // фиксируем память в ОЗУ, чтобы не было page fault

    char fname[32], lname[32], hname[32], rname[32];
    snprintf(fname, sizeof fname, "timer-m%d.csv", me);
    snprintf(lname, sizeof lname, "late-m%d.csv", me);
    snprintf(hname, sizeof hname, "hist-m%d.csv", me);
    snprintf(rname, sizeof rname, "report-m%d.txt", me);
    FILE *f = cfg.logs ? fopen(fname, "w") : nullptr;
    if (f) {
        setvbuf(f, nullptr, _IOFBF, 4 * 1024 * 1024);       // 4 МБ буфер: не сбрасываем на диск в горячем цикле
        fprintf(f, "cycle,exchange_us,complete\n");
    }
    FILE *fl = cfg.logs ? fopen(lname, "w") : nullptr;
    if (fl) {
        setvbuf(fl, nullptr, _IOFBF, 256 * 1024);
        fprintf(fl, "cycle,clock,status,exchange_us,over_us,start_delay_us,last_node,last_node_us,missing_nodes\n");
    }

    printf("машина %d из %d%s, узлов %d, мои:", me, M, me == 0 ? " (главная)" : "", V);
    for (int j = 0; j < P; j++) printf(" %d", me + M * j);
    printf("; карта %s, пакет %d Б, слот %ld мкс\n", cfg.iface, cfg.size, cfg.slot_us);
    if (core >= 0) printf("ядро процессора: %d (всего доступно %d)\n", core, ncpu);
    else           printf("ядро процессора: не привязано\n");
    char dt[32]; dur_text(cfg.time_s, dt, sizeof dt);
    if (me == 0) {
        if (cfg.time_s) printf("гоняем %s, это примерно %ld кругов. Прервать можно Ctrl+C, итог всё равно запишется\n", dt, cfg.time_s * 1000);
        else            printf("гоняем %ld кругов\n", cfg.cycles);
    } else printf("жду главную машину...\n");
    fflush(stdout);

    uint64_t next = now_ns() + 500000000ull;                // главной даём полсекунды проснуться
    const uint64_t t_finish = next + (uint64_t)cfg.time_s * SEC;
    uint64_t t_first = 0, t_last = 0, next_note = next + 10 * SEC;
    char t0s[40] = "-", t1s[40] = "-";

    Hist hist;
    long lost = 0, late = 0, last = -1;
    bool main_gone = false;

    for (long c = 0; !g_stop; c++) {
        uint32_t cyc, got = 0; int have = 0;
        uint64_t t_sync;
        double start_delay = -1;                            // на сколько опоздал старт круга (знает только главная)
        Frame fr;

        if (me == 0) {
            // главная: пакет узла 0 и есть "старт", ему слот 0, уйдёт первым
            if (cfg.time_s ? next >= t_finish : c >= cfg.cycles) break;
            uint64_t sched = next;
            busy_until(sched); next += period_ns;
            if (g_stop) break;
            if (next < now_ns()) next = now_ns() + period_ns;
            cyc = c;
            t_sync = now_ns();
            start_delay = (t_sync - sched) / 1000.0;
        } else {
            // остальные ждут пакет узла 0, по нему заводят таймер.
            // до первого пакета ждём сколько угодно, потом - 3 с: молчит дольше, значит главная пропала
            uint64_t dl = last >= 0 ? now_ns() + 3 * SEC : 0;
            for (;;) {
                if (!net_recv(&net, (1u << FR_DATA) | (1u << FR_STOP), dl, &fr) || fr.type == FR_STOP) {
                    if (!g_stop && dl && now_ns() > dl) main_gone = true;
                    g_stop = 1; break;
                }
                if (fr.id == 0 && (long)fr.cycle > last) break;
            }
            if (g_stop) break;
            t_sync = now_ns();
            cyc = fr.cycle; last = cyc;
            got |= 1u; have++;                              // он тоже считается принятым
            memcpy(&inbox[0], fr.data, std::min(fr.len, cfg.size));
        }
        if (c == 0) { t_first = t_sync; wall_clock(t0s, sizeof t0s); }
        std::fill(arr.begin(), arr.end(), 0);

        // шлём свои пакеты, каждый в своё время
        for (int j = 0; j < P; j++) {
            int v = me + M * j;
            busy_until(t_sync + (uint64_t)v * slot_ns);
            net_send(&net, FR_DATA, v, cyc, payload, cfg.size);
        }

        // ждём остальных
        uint64_t hard = t_sync + hard_ns;
        while (have < R && net_recv(&net, 1u << FR_DATA, hard, &fr)) {
            if (fr.cycle != cyc || fr.id >= V) continue;
            if ((got >> fr.id) & 1) continue;
            got |= 1u << fr.id; have++;
            arr[fr.id] = now_ns() - t_sync;
            memcpy(&inbox[fr.id * half], fr.data, std::min(fr.len, cfg.size));
        }
        uint64_t t_end = now_ns();                          // обмен всё
        t_last = t_end;
        bool ok = (have == R);
        double ex_us = (t_end - t_sync) / 1000.0;

        // обработка: прибавили единичку. после обмена, время не меряем
        for (int v = 0; v < V; v++)
            if ((got >> v) & 1)
                for (int i = 0; i < half; i++) inbox[v * half + i]++;

        if (f) fprintf(f, "%ld,%.2f,%d\n", (long)cyc, ex_us, ok);
        if (c >= 10) {                                      // первые 10 циклов не считаем, машины ещё просыпаются
            if (ok) hist.add(ex_us); else lost++;
            bool slow = ok && ex_us > (double)cfg.window_us;
            if (slow) late++;
            if ((slow || !ok) && fl) {
                // не уложились: пишем, когда это было, на сколько и кто пришёл последним / кого не дождались
                char clk[40]; wall_clock(clk, sizeof clk);
                int lastv = -1; uint64_t lastt = 0;
                char miss[200] = ""; size_t mlen = 0;
                for (int v = 0; v < V; v++) {
                    if (v % M == me) continue;              // свои узлы не ждём
                    if ((got >> v) & 1) { if (arr[v] >= lastt) { lastt = arr[v]; lastv = v; } }
                    else if (mlen + 4 < sizeof miss) mlen += snprintf(miss + mlen, sizeof miss - mlen, mlen ? " %d" : "%d", v);
                }
                fprintf(fl, "%ld,%s,%s,%.2f,%.2f,", (long)cyc, clk, ok ? "late" : "lost", ex_us, ex_us - cfg.window_us);
                if (start_delay >= 0) fprintf(fl, "%.2f", start_delay);
                fprintf(fl, ",");
                if (lastv >= 0) fprintf(fl, "%d,%.2f", lastv, lastt / 1000.0); else fprintf(fl, ",");
                fprintf(fl, ",%s\n", miss);
            }
        }

        // раз в 10 секунд главная говорит, что жива
        if (cfg.logs && me == 0 && t_end >= next_note) {
            next_note += 10 * SEC;
            printf("  прошло %.0f с: кругов %ld, не уложились %ld, потеряно %ld\n",
                   (t_end - t_first) / 1e9, c + 1, late, lost);
            fflush(stdout);
        }
    }
    // конец = конец последнего круга (а не момент, когда мы поняли, что пора заканчивать)
    uint64_t t_stop = t_last ? t_last : now_ns();
    wall_clock(t1s, sizeof t1s, now_ns() - t_stop);
    bool interrupted = g_stop && me == 0;

    if (me == 0) {                                          // остальным - "стоп", даже если нас прервали Ctrl+C
        busy_until(now_ns() + 2000000ull);
        net_send(&net, FR_STOP, 0, 0, nullptr, 0); net_send(&net, FR_STOP, 0, 0, nullptr, 0);
    }
    if (f) fclose(f);
    if (fl) fclose(fl);
    if (main_gone) printf("\nглавная машина молчит больше 3 с - заканчиваю\n");

    long total = (long)hist.n + lost;
    if (total > 0) {
        // гистограмма для графика в Excel: до лимита шаг 1 мкс, дальше столбики удваиваются (200-400, 400-800, ...)
        if (hist.n) {
            FILE *fh = fopen(hname, "w");
            if (fh) {
                fprintf(fh, "from_us,to_us,count\n");
                for (long a = (long)floor(hist.mn); a <= (long)floor(hist.mx) && a < cfg.window_us; a++)
                    fprintf(fh, "%ld,%ld,%llu\n", a, a + 1, (unsigned long long)hist.count(a, a + 1));
                for (long a = std::max(cfg.window_us, (long)floor(hist.mn)); a <= (long)hist.mx; a *= 2)
                    fprintf(fh, "%ld,%ld,%llu\n", a, a * 2, (unsigned long long)hist.count(a, a * 2));
                fprintf(fh, "lost,,%ld\n", lost);
                fclose(fh);
            }
        }

        g_rep = fopen(rname, "w");
        say("\n=== ОБМЕН: %d пакетов по %d Б, машин %d, это машина %d%s ===\n", V, cfg.size, M, me, me == 0 ? " (главная)" : "");
        say("начало %s, конец %s, длилось %.1f с%s\n", t0s, t1s, (t_stop - t_first) / 1e9, interrupted ? " (прервали Ctrl+C)" : "");
        say("карта %s, слот %ld мкс, лимит %ld мкс, ", cfg.iface, cfg.slot_us, cfg.window_us);
        if (core >= 0) say("ядро %d из %d\n", core, ncpu); else say("ядро не привязано\n");
        say("кругов в статистике: %ld (первые 10 не считаем)\n", total);
        if (hist.n) {
            say("время обмена, мкс: min=%.1f  медиана=%.1f  avg=%.1f  p99=%.1f  p99.9=%.1f  max=%.1f\n",
                hist.mn, hist.pct(0.5), hist.sum / hist.n, hist.pct(0.99), hist.pct(0.999), hist.mx);
            say("уложилось в %ld мкс: %ld из %ld кругов (%.3f%%)\n",
                cfg.window_us, (long)hist.n - late, total, 100.0 * ((long)hist.n - late) / total);
        }
        say("не уложились (дольше %ld мкс): %ld, потеряно (не дождались за 20 мс): %ld\n", cfg.window_us, late, lost);
        print_hist(hist, lost, cfg.window_us, cfg.hist_us);
        if (cfg.logs)
            say("\nфайлы: %s (каждый круг), %s (опоздания), %s (гистограмма), %s (этот итог)\n", fname, lname, hname, rname);
        else
            say("\nфайлы: %s (гистограмма), %s (этот итог)\n", hname, rname);
        if (me == 0) say("(главная цифра у машины 0, у остальных таймер стартует чуть позже)\n");
        if (g_rep) fclose(g_rep);
    }
    net_close(&net);
    return 0;
}
