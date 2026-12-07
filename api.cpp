// api.cpp - реализация API. Сырой Ethernet, свой EtherType.
// Если собрать с -DVULN, в разборе имени карты останется настоящая ошибка (для фаззинга).

#include "api.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <ctime>
#include <unistd.h>
#include <sched.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>

static const uint16_t ETYPE = 0x88B5;     // тип кадра с потолка
static const int MAX_NODES = 32;          // больше не лезет в маску uint32

#pragma pack(push, 1)
struct Hdr { uint8_t type; uint8_t id; uint32_t cycle; };
#pragma pack(pop)
static const int ETH = sizeof(struct ethhdr);
static const int OFF = ETH + sizeof(Hdr);

volatile int g_stop = 0;

uint64_t now_ns() {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
// спать не будем, будем нервно крутить цикл
void busy_until(uint64_t t) { while (now_ns() < t && !g_stop) {} }

// ================= конфиг =================

void cfg_default(Config *c) {
    memset(c, 0, sizeof *c);
    c->nodes = 10; c->machines = 2; c->machine = 0;
    snprintf(c->iface, sizeof c->iface, "eth0");
    c->cycles = 10000; c->size = 1024; c->slot_us = 9; c->window_us = 200; c->crash_at = 0;
    c->time_s = 0; c->cpu = CPU_AUTO; c->hist_us = 10; c->logs = 0;
}

static int fail(char *err, int errlen, const char *fmt, const char *a) {
    if (err && errlen > 0) snprintf(err, errlen, fmt, a);
    return -1;
}

// строку в число, с проверкой что это именно число и оно в рамках
static int to_num(const char *key, const char *val, long lo, long hi, long *out, char *err, int errlen) {
    char *end = 0;
    errno = 0;
    long x = strtol(val, &end, 10);
    if (val[0] == 0 || *end != 0 || errno) return fail(err, errlen, "%s: не число", key);
    if (x < lo || x > hi) return fail(err, errlen, "%s: вне допустимого диапазона", key);
    *out = x;
    return 0;
}

// длительность: число секунд, можно с буквой на конце: 90, 90s, 15m, 2h
static const long MAX_TIME_S = 7L * 24 * 3600;            // неделя, больше не бывает нужно
static int to_dur(const char *key, const char *val, long *out, char *err, int errlen) {
    char num[24];
    size_t n = strlen(val);
    if (n == 0 || n >= sizeof num) return fail(err, errlen, "%s: нужно время, например 60, 90s, 5m, 1h", key);
    memcpy(num, val, n + 1);                              // длину проверили выше, влезает
    long mul = 1;
    if (num[n - 1] == 's')      { mul = 1;    num[--n] = 0; }
    else if (num[n - 1] == 'm') { mul = 60;   num[--n] = 0; }
    else if (num[n - 1] == 'h') { mul = 3600; num[--n] = 0; }
    long x;
    if (to_num(key, num, 0, MAX_TIME_S / mul, &x, err, errlen)) return -1;
    *out = x * mul;
    return 0;
}

int cfg_set(Config *c, const char *key, const char *val, char *err, int errlen) {
    long x;
    if (!strcmp(key, "nodes"))     { if (to_num(key, val, 2, MAX_NODES, &x, err, errlen)) return -1; c->nodes = x; }
    else if (!strcmp(key, "machines"))  { if (to_num(key, val, 2, MAX_NODES, &x, err, errlen)) return -1; c->machines = x; }
    else if (!strcmp(key, "machine"))   { if (to_num(key, val, 0, MAX_NODES - 1, &x, err, errlen)) return -1; c->machine = x; }
    else if (!strcmp(key, "cycles"))    { if (to_num(key, val, 1, 1000000000L, &x, err, errlen)) return -1; c->cycles = x; }
    else if (!strcmp(key, "size"))      { if (to_num(key, val, 2, 1400, &x, err, errlen)) return -1; c->size = x; }
    else if (!strcmp(key, "slot_us"))   { if (to_num(key, val, 0, 100000, &x, err, errlen)) return -1; c->slot_us = x; }
    else if (!strcmp(key, "window_us")) { if (to_num(key, val, 1, 10000000L, &x, err, errlen)) return -1; c->window_us = x; }
    else if (!strcmp(key, "crash_at"))  { if (to_num(key, val, 0, 1000000000L, &x, err, errlen)) return -1; c->crash_at = x; }
    else if (!strcmp(key, "time"))      { if (to_dur(key, val, &x, err, errlen)) return -1; c->time_s = x; }
    else if (!strcmp(key, "hist_us"))   { if (to_num(key, val, 1, 10000, &x, err, errlen)) return -1; c->hist_us = x; }
    else if (!strcmp(key, "logs"))      { if (to_num(key, val, 0, 1, &x, err, errlen)) return -1; c->logs = x; }
    else if (!strcmp(key, "cpu")) {
        if (!strcmp(val, "auto")) c->cpu = CPU_AUTO;          // последнее доступное ядро
        else { if (to_num(key, val, -1, 1023, &x, err, errlen)) return -1; c->cpu = x; }   // -1 = не привязывать
    }
    else if (!strcmp(key, "iface")) {
#ifdef VULN
        char buf[16];
        strcpy(buf, val);                         // длину не проверили, привет переполнение
        snprintf(c->iface, sizeof c->iface, "%s", buf);
#else
        if (val[0] == 0 || strlen(val) >= sizeof c->iface) return fail(err, errlen, "%s: пустое или длиннее 15 символов", key);
        snprintf(c->iface, sizeof c->iface, "%s", val);
#endif
    }
    else return fail(err, errlen, "неизвестный параметр: %s", key);
    return 0;
}

int cfg_check(const Config *c, char *err, int errlen) {
    if (c->size % 2 != 0)            return fail(err, errlen, "%s", "size должно быть чётным");
    if (c->nodes % c->machines != 0) return fail(err, errlen, "%s", "nodes должно делиться на machines");
    if (c->machine >= c->machines)   return fail(err, errlen, "%s", "machine должно быть меньше machines");
    if (c->machines > c->nodes)      return fail(err, errlen, "%s", "machines не больше nodes");
    return 0;
}

// убираем пробелы по краям
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    return s;
}

int cfg_load(const char *path, Config *c, char *err, int errlen) {
    FILE *f = fopen(path, "r");
    if (!f) return fail(err, errlen, "не открывается файл %s", path);
    char line[256];
    int ln = 0, rc = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        if (!strchr(line, '\n') && !feof(f)) { rc = fail(err, errlen, "строка %s слишком длинная", "в файле"); break; }
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;                                // всё после # - комментарий
        char *s = trim(line);
        if (*s == 0) continue;                              // пустая строка
        char *eq = strchr(s, '=');
        if (!eq) { rc = fail(err, errlen, "нет знака = в строке: %s", s); break; }
        *eq = 0;
        if (cfg_set(c, trim(s), trim(eq + 1), err, errlen)) { rc = -1; break; }
    }
    fclose(f);
    if (rc) return rc;
    return cfg_check(c, err, errlen);
}

// ================= сеть =================

int net_init(Net *n, const Config *c) {
    memset(n, 0, sizeof *n);
    n->machine = c->machine; n->machines = c->machines; n->crash_at = c->crash_at;
    n->fd = socket(AF_PACKET, SOCK_RAW, htons(ETYPE));
    if (n->fd < 0) { perror("socket (а sudo где?)"); return -1; }
    int ifindex = if_nametoindex(c->iface);
    if (!ifindex) { printf("нет карты %s, смотри ls /sys/class/net\n", c->iface); return -1; }
    struct ifreq ifr; memset(&ifr, 0, sizeof ifr); snprintf(ifr.ifr_name, IFNAMSIZ, "%s", c->iface);
    ioctl(n->fd, SIOCGIFHWADDR, &ifr);
    struct sockaddr_ll sll; memset(&sll, 0, sizeof sll);
    sll.sll_family = AF_PACKET; sll.sll_protocol = htons(ETYPE); sll.sll_ifindex = ifindex;
    if (bind(n->fd, (struct sockaddr *)&sll, sizeof sll) < 0) { perror("bind"); return -1; }
    memcpy(n->sll, &sll, sizeof sll);
    struct ethhdr *eh = (struct ethhdr *)n->tx;               // заголовок для всех кадров один: широковещание
    memset(eh->h_dest, 0xff, 6); memcpy(eh->h_source, ifr.ifr_hwaddr.sa_data, 6); eh->h_proto = htons(ETYPE);
    int prio = 6;
    setsockopt(n->fd, SOL_SOCKET, SO_PRIORITY, &prio, sizeof prio);
#ifdef SO_BUSY_POLL
    int bp = 50;
    setsockopt(n->fd, SOL_SOCKET, SO_BUSY_POLL, &bp, sizeof bp);
#endif
    return 0;
}

// тут мы нарочно роняем программу: пишем по нулевому адресу
static int *volatile g_bad = nullptr;                 // volatile, чтобы компилятор не догадался, что тут ноль
__attribute__((noinline)) static void trigger_crash() { *g_bad = 42; }

int net_send(Net *n, int type, int id, uint32_t cycle, const uint8_t *data, int len) {
    if (n->crash_at && cycle >= (uint32_t)n->crash_at) trigger_crash();
    if (len > 1400) len = 1400;
    Hdr *h = (Hdr *)(n->tx + ETH);
    h->type = type; h->id = id; h->cycle = cycle;
    if (data && len > 0) memcpy(n->tx + OFF, data, len); else len = 0;
    return sendto(n->fd, n->tx, OFF + len, 0, (struct sockaddr *)n->sll, sizeof(struct sockaddr_ll)) < 0 ? -1 : 0;
}

// ждём чужой кадр нужного типа. свои пропускаем: узел v принадлежит машине v % machines
int net_recv(Net *n, unsigned type_mask, uint64_t deadline_ns, Frame *out) {
    unsigned spin = 0;
    while (!g_stop) {
        if (deadline_ns && (++spin & 63u) == 0 && now_ns() > deadline_ns) return 0;
        ssize_t r = recv(n->fd, n->rx, sizeof n->rx, MSG_DONTWAIT);
        if (r < OFF) continue;
        Hdr *h = (Hdr *)(n->rx + ETH);
        if (h->id % n->machines == n->machine) continue;
        if (h->type < 32 && (type_mask & (1u << h->type))) {   // сдвиг на 32 и больше в C++ запрещён
            out->type = h->type; out->id = h->id; out->cycle = h->cycle;
            out->data = n->rx + OFF; out->len = (int)r - OFF;
            return 1;
        }
    }
    return 0;
}

void net_close(Net *n) { if (n->fd > 0) close(n->fd); n->fd = -1; }

// ================= процессор =================

// Программа однопоточная, но Linux может перекидывать её с ядра на ядро. Каждый переезд -
// остывший кэш и лишние микросекунды. Поэтому прибиваем её к одному ядру.
int cpu_pin(int cpu, int *ncpu, char *err, int errlen) {
    cpu_set_t can;                                        // ядра, на которых нам вообще разрешено работать
    CPU_ZERO(&can);
    if (sched_getaffinity(0, sizeof can, &can)) return fail(err, errlen, "%s", "не узнать, какие ядра доступны");
    if (ncpu) *ncpu = CPU_COUNT(&can);
    if (cpu == CPU_AUTO)                                  // берём последнее: на нулевое часто валятся прерывания
        for (int i = CPU_SETSIZE - 1; i >= 0; i--) if (CPU_ISSET(i, &can)) { cpu = i; break; }
    if (cpu < 0 || cpu >= CPU_SETSIZE || !CPU_ISSET(cpu, &can)) {
        if (err && errlen > 0) snprintf(err, errlen, "ядра %d нет, доступно ядер: %d (номера с 0)", cpu, CPU_COUNT(&can));
        return -1;
    }
    cpu_set_t one;
    CPU_ZERO(&one); CPU_SET(cpu, &one);
    if (sched_setaffinity(0, sizeof one, &one)) return fail(err, errlen, "%s", "не получилось привязать к ядру");
    return cpu;
}
