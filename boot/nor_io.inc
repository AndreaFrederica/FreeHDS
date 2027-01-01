#if !defined(UBL_SPI1_AB) || defined(DROP_SPI0)
static bool fault;
#endif
static uint8_t cmd(uint8_t op) {
    select_bus(true);
    B.xfer(op);
    uint8_t r = B.xfer(255);
    select_bus(false);
    return r;
}
static bool wait_ready(void) {
    for (unsigned n = 0; n < 600000; n++)
        if (!(cmd(5) & 1))
            return true;
    return false;
}
static void begin(uint8_t op, uint32_t a) {
    select_bus(true);
    B.xfer(op);
    B.xfer(a >> 16);
    B.xfer(a >> 8);
    B.xfer(a);
}
static bool rd(void *ctx, uint32_t a, void *dst, size_t n) {
    (void)ctx;
#if defined(UBL_SPI1_AB) && !defined(DROP_SPI0)
#if defined(BIOS_DISK) && !defined(BIOS_PAIR)
    // Only reads of the linked BIOS overlay are allowed beyond the A/B slots.
    if (a >= DROP_BASE && a < DROP_BASE + DROP_BYTES && n <= DROP_BASE + DROP_BYTES - a) {
        // In bounds.
    } else
#endif
    if (a < JOURNAL_A || a >= NOR_LIMIT || n > NOR_LIMIT - a) return false;
#endif
    if (a >= DF_SIZE || n > DF_SIZE - a || !wait_ready())
        return false;
    begin(3, a);
    uint8_t *p = dst;
    while (n--)
        *p++ = B.xfer(255);
    select_bus(false);
    return true;
}
#if !defined(UBL_SPI1_AB) || defined(DROP_SPI0)
void df_read(uint32_t a, void *p, size_t n) {
    if (!rd(NULL, a, p, n)) {
        memset(p, 255, n);
        fault = true;
    }
}
#endif
static bool write_enable(uint32_t a, size_t n) {
    if (a < NOR_FIRST || a >= NOR_LIMIT || !n || n > NOR_LIMIT - a || !wait_ready())
        return false;
    B.feed();
    select_bus(true);
    B.xfer(6);
    select_bus(false);
    return (cmd(5) & 3) == 2;
}
static bool erase(void *ctx, uint32_t a, uint32_t n) {
    if (n != 4096 || a % 4096 || !write_enable(a, n))
        return false;
    begin(0x20, a);
    select_bus(false);
    uint8_t b[64];
    for (unsigned i = 0; i < n; i += 64) {
        if (!rd(ctx, a + i, b, 64))
            return false;
        for (unsigned j = 0; j < 64; j++)
            if (b[j] != 255)
                return false;
    }
    return true;
}
static bool program(void *ctx, uint32_t a, const void *src, size_t n) {
    if (n > 256 - a % 256 || !write_enable(a, n))
        return false;
    begin(2, a);
    const uint8_t *p = src;
    for (unsigned i = 0; i < n; i++)
        B.xfer(p[i]);
    select_bus(false);
    uint8_t b[256];
    return rd(ctx, a, b, n) && !memcmp(b, p, n);
}
