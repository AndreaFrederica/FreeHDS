// CTest needs no vendor files. Pass local UPP paths to exercise complete streams.
#include "loader/upp.h"
#include <assert.h>
#include <stdio.h>

static unsigned mcu_bytes;
static int sink(unsigned slot, const void *p, unsigned n) {
    assert(p && n && (slot == 0 || slot == 4));
    if (slot == 4) mcu_bytes += n;
    return 1;
}

static int read_package(FILE *f, unsigned chunk, int corrupt) {
    uint8_t buf[512];
    unsigned n, total = 0;
    rewind(f);
    mcu_bytes = 0;
    upp_reset();
    while ((n = fread(buf, 1, chunk, f))) {
        if (corrupt && total <= 200 && total + n > 200) buf[200 - total] ^= 1;
        if (!upp_feed(buf, n, sink)) return 0;
        total += n;
    }
    return !ferror(f) && upp_finish() && mcu_bytes;
}

int main(int argc, char **argv) {
    uint8_t blank[200] = {0};
    upp_reset();
    assert(!upp_finish());
    assert(upp_feed(blank, 199, sink) && !upp_finish());
    assert(!upp_feed(blank + 199, 1, sink) && !mcu_bytes);
    for (int i = 1; i < argc; ++i) {
        FILE *f = fopen(argv[i], "rb");
        assert(f);
        assert(read_package(f, 127, 0));
        assert(!read_package(f, 512, 1));
        assert(read_package(f, 512, 0));
        assert(!upp_feed(blank, 1, sink));
        fclose(f);
        puts(argv[i]);
    }
    return 0;
}
