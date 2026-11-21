#include "api.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    FILE *f = fopen("/tmp/fuzz_in.ini", "wb");
    if (!f) return 0;
    fwrite(data, 1, size, f); fclose(f);
    Config c; char err[160];
    cfg_default(&c);
    cfg_load("/tmp/fuzz_in.ini", &c, err, sizeof err);
    return 0;
}
#else
int main(int argc, char **argv) {
    if (argc < 2) { printf("%s <файл конфига>\n", argv[0]); return 1; }
    Config c; char err[160];
    cfg_default(&c);
    int rc = cfg_load(argv[1], &c, err, sizeof err);
    printf("%s\n", rc ? err : "ok");
    return 0;                                   // даже если конфиг плохой, это не падение
}
#endif
