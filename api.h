// api.h - маленькое API для обмена: конфиг, инициализация, отправка, приём.
#pragma once
#include <cstdint>
#include <cstddef>

enum { FR_DATA = 1, FR_STOP = 2 };

enum { CPU_NONE = -1, CPU_AUTO = -2 };   // особые значения параметра cpu

// все настройки программы, их читаем из config.ini
struct Config {
    int  nodes;        // сколько всего узлов в обмене
    int  machines;     // сколько машин (узлы делятся между ними поровну)
    int  machine;      // номер этой машины, 0 = главная
    char iface[16];    // имя сетевой карты
    long cycles;       // сколько циклов гоняем (если time = 0)
    int  size;         // размер пакета, байт
    long slot_us;      // пауза между узлами, мкс
    long window_us;    // лимит на обмен, мкс: что дольше - пишем в late-mN.csv
    long crash_at;     // с какого цикла нарочно упасть, 0 = не падать
    long time_s;       // сколько секунд гонять обмен, 0 = считать по cycles
    int  cpu;          // ядро процессора: CPU_AUTO = последнее, CPU_NONE = не привязывать, иначе номер
    int  hist_us;      // ширина столбика гистограммы, мкс
    int  logs;         // 1 = писать все логи (по умолчанию), 0 = минимум (только итог и гистограмма)
};

// принятый кадр
struct Frame {
    int type, id;
    uint32_t cycle;
    const uint8_t *data;   // указывает внутрь буфера API, живёт до следующего net_recv
    int len;
};

// состояние сети, внутрь лучше не лазить
struct Net {
    int fd;
    int machine, machines;
    long crash_at;
    uint8_t sll[32];       // sockaddr_ll
    uint8_t tx[2048];
    uint8_t rx[2048];
};

// ---- конфиг ----
void cfg_default(Config *c);                                              // значения по умолчанию
int  cfg_set(Config *c, const char *key, const char *val, char *err, int errlen);  // одна пара ключ=значение
int  cfg_check(const Config *c, char *err, int errlen);                  // всё ли разумно
int  cfg_load(const char *path, Config *c, char *err, int errlen);       // прочитать файл. 0 = ок

// ---- сеть ----
int  net_init(Net *n, const Config *c);                                   // открыть сокет. 0 = ок
int  net_send(Net *n, int type, int id, uint32_t cycle, const uint8_t *data, int len);
int  net_recv(Net *n, unsigned type_mask, uint64_t deadline_ns, Frame *out);  // 1 = кадр есть, 0 = время вышло
void net_close(Net *n);

// ---- процессор ----
// привязать программу к одному ядру. cpu = номер или CPU_AUTO (последнее доступное).
// вернёт номер ядра или -1 (текст ошибки в err). в *ncpu - сколько ядер вообще доступно
int  cpu_pin(int cpu, int *ncpu, char *err, int errlen);

// ---- время ----
extern volatile int g_stop;
uint64_t now_ns();
void busy_until(uint64_t t_ns);
