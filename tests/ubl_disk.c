// Test the real BOT, FAT, updater and A/B transaction over fake NOR/MCU flash.
#define main transport_main
#include "ubl_transport.c"
#undef main
#include "loader/drop.h"
#include "stockfat.h"
static uint8_t data[DF_SIZE], original[DF_SIZE], blob[1300000];
static bool unreadable, full;
static uint32_t log_addr = DF_MLOG_BASE + 8192;
static unsigned checked;
bool drop_storage(void) { return true; }
enum stockfat stockfat_range(uint32_t a, uint32_t b) {
  assert(a >= DF_MLOG_BASE && b == a + 4096 && b <= DF_MLOG_END);
  return unreadable                  ? SF_UNREADABLE
         : full || a == DF_MLOG_BASE ? SF_USED
                                     : SF_FREE;
}
bool drop_read(uint32_t a, void *p, unsigned n) {
  assert(a >= DF_MLOG_BASE && a + n <= DF_MLOG_END);
  memcpy(p, data + a, n);
  return true;
}
bool drop_program(uint32_t a, const void *p, unsigned n) {
  assert(a >= DF_MLOG_BASE + 4096 && a + n <= DF_MLOG_END &&
         (a & ~4095U) != log_addr && n <= 256 - a % 256);
  write_bytes(data + a, p, n);
  return true;
}
bool drop_erase(uint32_t a) {
  assert(a >= DF_MLOG_BASE + 4096 && a < DF_MLOG_END && a != log_addr &&
         !(a % 4096));
  write_bytes(data + a, NULL, 4096);
  return true;
}
static void bot(unsigned op, unsigned lba, uint8_t *buf) {
  uint8_t c[31] = {85, 83, 66, 67, 1}, p[64];
  c[14] = 10;
  c[15] = op;
  c[19] = lba >> 8;
  c[20] = lba;
  c[23] = 1;
  if (op == 0x1b)
    c[19] = 2;
  else
    c[9] = 2;
  if (op == 0x28)
    c[12] = 128;
  assert(msc_wants_out());
  msc_out(c, 31);
  msc_poll(1, true);
  if (buf)
    for (int i = 0; i < 512; i += 64) {
      if (op == 0x28) {
        assert(msc_in(buf + i) == 64);
      } else {
        assert(msc_wants_out());
        msc_out(buf + i, 64);
      }
      msc_poll(1, true);
    }
  assert(msc_in(p) == 13 && !p[12]);
  assert(!msc_busy());
}
static void link12(uint8_t *fat, unsigned c, unsigned next) {
  uint8_t *p = fat + c * 3 / 2;
  if (c & 1) {
    p[0] = (p[0] & 15) | (next << 4);
    p[1] = next >> 4;
  } else {
    p[0] = next;
    p[1] = (p[1] & 240) | (next >> 8);
  }
}
static unsigned cl(unsigned i) { return 2 + (i * 17) % 320; }
static void entry(uint8_t *p, const char *s, unsigned c, unsigned len) {
  memcpy(p, s, 11);
  memcpy(p + 26, &c, 2);
  memcpy(p + 28, &len, 4);
}
static void install_test(const char *ext, unsigned n, uint32_t *rec, bool ok,
                         int damage) {
  uint8_t root[512] = {0}, fat[512], tmp[512] = {0};
  uint32_t before = crc32(0, bytes, sizeof bytes);
  assert(drop_open());
  bot(0x28, 0, tmp);
  assert(tmp[510] == 85 && tmp[511] == 170);
  bot(0x28, 1, fat);
  unsigned clusters = (n + 4095) / 4096;
  entry(root, ext, 2, n);
  for (unsigned i = 0; i < clusters; i++)
    link12(fat, cl(i), i + 1 == clusters ? 4095 : cl(i + 1));
  if (damage == 2)
    link12(fat, 2, 2);
  if (rec) {
    entry(root + 32, "VERIFY  OK ", cl(clusters), 16);
    link12(fat, cl(clusters), 4095);
    memcpy(tmp, rec, 16);
    bot(0x2a, 4 + (cl(clusters) - 2) * 8, tmp);
  }
  for (int i = (n - 1) / 512; i >= 0; i--) {
    unsigned lba = 4 + (cl(i / 8) - 2) * 8 + i % 8;
    if (i == 1 && damage == 3)
      continue;
    bot(0x2a, lba, blob + i * 512);
    if (!i) {
      bot(0x2a, lba, blob);
      bot(0x28, lba, tmp);
      assert(!memcmp(tmp, blob, 512));
    }
  }
  if (damage == 1)
    root[28] ^= 1;
  bot(0x2a, 2, root);
  bot(0x2a, 1, fat);
  assert(before == crc32(0, bytes, sizeof bytes));
  if (damage != 4)
    bot(0x1b, 0, NULL);
  assert(drop_close(true) == ok);
  if (!ok)
    assert(before == crc32(0, bytes, sizeof bytes));
  assert(!memcmp(data, original, sizeof data));
  checked++;
}
static unsigned load(const char *name) {
  FILE *f = fopen(name, "rb");
  assert(f);
  unsigned n = fread(blob, 1, sizeof blob, f);
  assert(feof(f));
  fclose(f);
  return n;
}
int main(int argc, char **argv) {
#ifdef BIOS_PAIR
  if (argc == 2 && !strcmp(argv[1], "pipe")) return transport_main(argc, argv);
#endif
  assert(argc >= 3);
  memset(data, 255, sizeof data);
  data[log_addr + 4095] = 0;
  memcpy(original, data, sizeof data);
  memset(nor, 255, sizeof nor);
#ifdef BIOS_PAIR
  assert(argc >= 4 && load(argv[3]) == BIOS_FILE);
  memcpy(flash, blob, SLOT_BYTES);
  memcpy(at(DISK_A, DROP_BYTES), blob + SLOT_BYTES, DROP_BYTES);
#else
  image(flash, 39);
#endif
  start_loader();
  full = true;
  assert(!drop_open());
  full = false;
  unreadable = true;
  assert(!drop_open());
  unreadable = false;
  assert(drop_open());
  bot(0x2a, 4,
      blob); // abandoned transfer, next open reclaims only its tagged block
  assert(drop_open() && drop_close(false));
  assert(!memcmp(data, original, sizeof data));
  unsigned n = load(argv[1]);
  uint32_t rec[] = {COMMIT_MAGIC, n, crc32(0, blob, n), 0};
  rec[3] = ~(rec[0] ^ rec[1] ^ rec[2]);
  for (int i = 1; i <= 4; i++)
    install_test("APP     BIN", n, rec, false, i);
  blob[n - 1] ^= 1;
  install_test("APP     BIN", n, rec, false, 0);
  blob[n - 1] ^= 1;
  install_test("APP     BIN", n, rec, true, 0);
  assert(!memcmp(blob, update_flash(APP_LINK_BASE), n));
  for (int i = 3; i < argc; i++) {
#ifdef BIOS_PAIR
    if (i == 3) continue;
#endif
    n = load(argv[i]);
    uint32_t audit[] = {0x31505055, crc32(0, blob, n),
                        n > 500000 ? OWON882_CRC : OPENHDS_CRC, 0x1234abcd};
    blob[n - 1] ^= 1;
    install_test("SCOPE   UPP", n, audit, false, 0);
    blob[n - 1] ^= 1;
    install_test("SCOPE   UPP", n, audit, true, 0);
    assert(stock_ready());
  }
  n = load(argv[2]);
#ifdef BIOS_PAIR
  assert(n == BIOS_FILE && service_disk_ok());
  unsigned positions[] = {512, SLOT_BYTES, BIOS_PAYLOAD + 4, BIOS_PAYLOAD + 16, BIOS_FILE - 1};
  for (unsigned i = 0; i < sizeof positions / sizeof *positions; ++i) {
    blob[positions[i]] ^= 1;
    if (positions[i] < n - 4) {
      uint32_t sum = crc32(0, blob, n - 4);
      memcpy(blob + n - 4, &sum, 4);
    }
    uint32_t before = crc32(0, nor, sizeof nor);
    install_test("LOADER  UBL", n, NULL, false, 0);
    assert(before == crc32(0, nor, sizeof nor));
    load(argv[2]);
  }
  install_test("LOADER  UBL", n, NULL, true, 0);
  assert(pending && recover(&s) == TRIAL);
  mail[2] = 0x55424c54;
  mail[3] = ~mail[2];
  start_loader();
  assert(service_disk_address() == DISK_B && service_disk_ok());
  *at(DISK_B, 1) ^= 1;
  assert(!service_keep() && recover(&s) == BOOT);
  mail[2] = 0;
  start_loader();
  assert(service_disk_address() == DISK_A && service_disk_ok());
#endif
  install_test("LOADER  UBL", n, NULL, true, 0);
  assert(pending && recover(&s) == TRIAL);
#ifdef BIOS_PAIR
  mail[2] = 0x55424c54;
  start_loader();
  assert(service_keep() && !trial && recover(&s) == BOOT);
  assert(service_disk_address() == DISK_B && service_disk_ok());
  assert(!memcmp(flash, blob, SLOT_BYTES));
  assert(!memcmp(at(DISK_B, DROP_BYTES), blob + SLOT_BYTES, DROP_BYTES));
  // Simulate the following release, including a changed disk module, going back to A.
  uint32_t version, sum;
  memcpy(&version, blob + 260, 4);
  ++version;
  memcpy(blob + 260, &version, 4);
  memcpy(blob + BIOS_PAYLOAD + 4, &version, 4);
  blob[SLOT_BYTES + 9] ^= 1;
  sum = crc32(0, blob + SLOT_BYTES, DROP_BYTES);
  memcpy(blob + 264, &sum, 4);
  sum = crc32(0, blob, SLOT_IMAGE_MAX);
  memcpy(blob + SLOT_IMAGE_MAX, &sum, 4);
  sum = crc32(0, blob, n - 4);
  memcpy(blob + n - 4, &sum, 4);
  uint32_t old_disk = crc32(0, at(DISK_B, DROP_BYTES), DROP_BYTES);
  install_test("FULL    UBL", n, NULL, true, 0);
  assert(pending && recover(&s) == TRIAL);
  mail[2] = 0x55424c54;
  start_loader();
  assert(service_disk_address() == DISK_A && service_keep());
  assert(crc32(0, at(DISK_B, DROP_BYTES), DROP_BYTES) == old_disk);
#endif
  printf("disk OK: %u file cases, protected logs, FAT, low space, interrupted "
         "session, BOT and A/B trial\n",
         checked);
}
