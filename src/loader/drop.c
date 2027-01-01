// Linked with Stage 1. Only reachable while the UART queue contains the
// verified overlay.
#include "drop.h"
#include "crc32.h"
#include "recovery.h"
#include "stockfat.h"
#include "update.h"
#include <string.h>

// A 1.25 MiB FAT12 volume. The host never sees the stock FAT or the physical
// log ring.
#define CLUSTERS 320U
#define DATA (8 * CLUSTERS)
#define BLOCKS ((DATA + 6) / 7)
#define META (drop_window() + 4096)
#define FAT (META + 512)
#define ROOT (META + 1024)
#define BUF (drop_window() + DROP_BUFFER)
_Static_assert(UPDATE_WINDOW >= 7680 && FLASH_PAGE + 512 <= 4096,
               "disk window");
static uint16_t blocks[BLOCKS];
static uint8_t written[BLOCKS];
static bool failed;
bool drop_ejected;
static unsigned cluster, sector;
static const uint8_t bpb[] = {
    0xeb, 0x3c, 0x90,        'F', 'R', 'E', 'E', 'H', 'D',  'S', ' ', 0,   2,
    8,    1,    0,           1,   32,  0,   4,   10,  0xf8, 1,   0,   32,  0,
    1,    0,    [38] = 0x29, 1,   0,   0,   1,   'F', 'R',  'E', 'E', 'H', 'D',
    'S',  ' ',  ' ',         ' ', ' ', 'F', 'A', 'T', '1',  '2', ' ', ' ', ' '};
static uint32_t address(unsigned i) {
  return DF_MLOG_BASE + blocks[i] * DF_SECTOR;
}

// Each borrowed block carries its own ownership record before any data. No host
// LBA maps to the first 512 bytes. A torn tag is quarantined, never interpreted
// as a free block.
static bool mark(uint32_t a, bool create) {
  uint32_t tag[] = {0x53444846, 0x4b534944, a, ~a, 0};
  tag[4] = crc32(0, tag, 16);
  if (create)
    return drop_program(a, tag, sizeof tag);
  return !memcmp(drop_window(), tag, sizeof tag);
}
static bool blank(uint32_t a) {
  uint8_t *p = drop_window();
  if (!drop_read(a, p, DF_SECTOR))
    return false;
  // Reclaim abandoned staging sectors only if the complete header still
  // matches.
  if (mark(a, false))
    return drop_erase(a);
  for (unsigned i = 0; i < DF_SECTOR; ++i)
    if (p[i] != 255)
      return false;
  return true;
}
static bool program_sector(uint32_t a, const uint8_t *p) {
  return drop_program(a, p, 256) && drop_program(a + 256, p + 256, 256);
}
static bool write_sector(uint32_t lba, const uint8_t *p) {
  if (failed || drop_ejected || lba >= DATA + 4)
    return false;
  if (lba < 4) {
    memcpy(META + 512 * lba, p, 512);
    return true;
  }
  unsigned i = (lba - 4) / 7, j = (lba - 4) % 7;
  uint32_t a = address(i);
  unsigned off = (j + 1) * 512;
  failed = true;
  if (!written[i] && !mark(a, true))
    return false;
  if (written[i] & (1U << j)) {
    // Repeated writes are allowed. Power loss discards the entire uncommitted
    // disk.
    if (!drop_read(a, drop_window(), DF_SECTOR) || !mark(a, false) ||
        !drop_erase(a) || !mark(a, true))
      return false;
    for (unsigned k = 0; k < 7; k++) {
      unsigned pos = (k + 1) * 512;
      if (k != j && (written[i] & (1U << k)) &&
          !program_sector(a + pos, drop_window() + pos))
        return false;
    }
  }
  if (!program_sector(a + off, p))
    return false;
  written[i] |= 1U << j;
  failed = false;
  return true;
}
static bool read_sector(void *ctx, uint32_t lba, uint8_t *p) {
  (void)ctx;
  if (lba >= DATA + 4)
    return false;
  if (lba < 4)
    memcpy(p, META + 512 * lba, 512);
  else {
    unsigned i = (lba - 4) / 7, j = (lba - 4) % 7;
    if (written[i] & (1U << j))
      return drop_read(address(i) + 512 * (j + 1), p, 512);
    memset(p, 0, 512);
  }
  return true;
}
static enum msc_media media(void *ctx) {
  (void)ctx;
  return drop_ejected ? MSC_ABSENT : MSC_READY;
}
static uint32_t capacity(void *ctx) {
  (void)ctx;
  return DATA + 4;
}
static void eject(void *ctx, bool load) {
  (void)ctx;
  if (!load)
    drop_ejected = true;
}
static const struct msc_ops ops = {media, capacity, read_sector, eject, NULL};

bool drop_open(void) {
  if (!drop_storage())
    return false;
  unsigned count = 0;
  for (unsigned i = 0; i < DF_MLOG_SECTORS && count < BLOCKS; ++i) {
    update_feed();
    uint32_t a = DF_MLOG_BASE + i * DF_SECTOR;
    enum stockfat f = stockfat_range(a, a + DF_SECTOR);
    if (f == SF_UNREADABLE)
      return false;
    if (f == SF_FREE && blank(a))
      blocks[count++] = i;
  }
  if (count < BLOCKS)
    return false;
  memset(written, 0, sizeof written);
  memset(META, 0, 2048);
  memcpy(META, bpb, sizeof bpb);
  META[510] = 0x55;
  META[511] = 0xaa;
  FAT[0] = 0xf8;
  FAT[1] = FAT[2] = 255;
  drop_ejected = failed = false;
  msc_init(&ops, BUF);
  msc_wave_disk(NULL, write_sector);
  return true;
}

static unsigned get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t size_of(const uint8_t *p) {
  return get16(p + 28) | (uint32_t)get16(p + 30) << 16;
}
static unsigned next_cluster(unsigned c) {
  return (get16(FAT + c * 3 / 2) >> (4 * (c & 1))) & 4095;
}
static void rewind_file(const uint8_t *entry) {
  cluster = get16(entry + 26);
  sector = 0;
}
bool drop_next(void) {
  if (cluster < 2 || cluster >= CLUSTERS + 2)
    return false;
  unsigned n = (cluster - 2) * 8 + sector;
  if (!(written[n / 7] & (1U << (n % 7))) || !read_sector(NULL, n + 4, BUF))
    return false;
  if (++sector == 8) {
    cluster = next_cluster(cluster);
    sector = 0;
  }
  update_feed();
  return true;
}
static bool last(void) {
  return (sector ? next_cluster(cluster) : cluster) >= 0xff8;
}

#ifdef DROP_UPP
// API of the supplied streaming UpgradePack reader. The existing host audit
// binds the raw package to the backed-up unit. Only the MCU payload is ever
// sent to the installer.
extern void upp_reset(void);
extern int upp_feed(uint8_t *, unsigned,
                    int (*)(unsigned, const void *, unsigned));
extern int upp_finish(void);
static uint32_t app_crc, app_bytes;
static bool writing;
static int receive(unsigned slot, const void *p, unsigned n) {
  if (!slot)
    return 1;
  if (slot != 4 || n > APP_LINK_END - APP_LINK_BASE - app_bytes)
    return 0;
  app_crc = crc32(app_crc, p, n);
  app_bytes += n;
  return !writing || drop_push(p, n);
}
#endif

static bool install_file(void) {
  if (memcmp(META + 11, bpb + 11, 17))
    return false;
  const uint8_t *file = NULL, *check = NULL;
  for (const uint8_t *p = ROOT; p < ROOT + 1024 && *p; p += 32) {
    if (*p == 0xe5 || (p[11] & 0x18))
      continue;
    if (!memcmp(p + 8, "BIN", 3) || !memcmp(p + 8, "UPP", 3) ||
        !memcmp(p + 8, "UBL", 3)) {
      if (file)
        return false;
      file = p;
    } else if (!memcmp(p + 8, "COM", 3) || !memcmp(p + 8, "OK ", 3)) {
      if (check)
        return false;
      check = p;
    }
  }
  if (!file || !size_of(file) || size_of(file) > DATA * 512)
    return false;
  const bool loader = file[8] == 'U' && file[9] == 'B',
             upp = file[8] == 'U' && !loader;
  uint32_t record[4] = {0};
  if (loader) {
    if (size_of(file) != BIOS_FILE || check)
      return false;
  } else {
    if (!check || size_of(check) != sizeof record)
      return false;
    rewind_file(check);
    if (!drop_next() || !last())
      return false;
    memcpy(record, BUF, sizeof record);
    if (!upp && (record[0] != COMMIT_MAGIC || record[1] != size_of(file) ||
                 record[3] != ~(record[0] ^ record[1] ^ record[2])))
      return false;
  }
  uint32_t expected = record[2], len = size_of(file);
  for (unsigned pass = 0; pass < 2; ++pass) {
    uint32_t raw = 0;
#ifdef BIOS_PAIR
    uint32_t version = 0, want = 0, disk = 0;
#endif
    rewind_file(file);
    if (pass && loader)
      return drop_loader();
#ifdef DROP_UPP
    writing = pass;
    if (upp) {
      upp_reset();
      app_bytes = app_crc = 0;
    }
#else
    if (upp)
      return false;
#endif
    for (unsigned left = size_of(file); left;) {
      unsigned n = left < 512 ? left : 512;
      if (!drop_next())
        return false;
      if (loader && left == BIOS_FILE) {
        uint32_t h[2];
        memcpy(h, BUF + 256, sizeof h);
#ifdef BIOS_PAIR
        version = h[1];
        memcpy(&want, BUF + 264, 4);
#endif
        if (h[0] != LOADER_TAG_MAGIC || !h[1])
          return false;
      }
#ifdef BIOS_PAIR
      if (loader && left == BIOS_FILE - SLOT_BYTES + 512) {
        uint32_t core;
        memcpy(&core, BUF + 508, 4);
        if (crc32(raw, BUF, 508) != core) return false;
      }
      if (loader && left <= BIOS_FILE - SLOT_BYTES)
        disk = crc32(disk, BUF, left == 512 ? 256 : 512);
#endif
      if (loader && left == 512) {
#ifdef BIOS_PAIR
        uint32_t meta[4];
        memcpy(meta, BUF+256, sizeof meta);
        for (unsigned i = 272; i < 508; ++i) if (BUF[i]) return false;
        if (disk != want || version != meta[1]) return false;
        if (meta[0] != BIOS_MAGIC || meta[1] <= LOADER_VERSION || meta[2] != SLOT_BYTES || meta[3] != DROP_BYTES)
          return false;
#endif
        n -= 4;
        memcpy(&expected, BUF + n, 4);
      }
      raw = crc32(raw, BUF, n);
#ifdef DROP_UPP
      if (upp) {
        if (!upp_feed(BUF, n, receive))
          return false;
      } else
#endif
          if (pass && !drop_push(BUF, n))
        return false;
      left -= left < 512 ? left : 512;
    }
    if (!last())
      return false;
#ifdef DROP_UPP
    if (upp) {
      if (!upp_finish() || record[0] != 0x31505055 || raw != record[1])
        return false;
      len = APP_LINK_END - APP_LINK_BASE;
      memset(BUF, 255, 512);
      while (app_bytes < len)
        if (!receive(4, BUF, len - app_bytes < 512 ? len - app_bytes : 512))
          return false;
      raw = app_crc;
    }
#endif
    if (raw != expected ||
        (!pass && !loader && !drop_begin(len, expected, record[3], upp)))
      return false;
  }
  return drop_finish();
}

bool drop_close(bool install) {
  bool ok = !install || (drop_ejected && !failed && install_file());
  if (update_receiving())
    update_launch_failed("Disk read failed");
  for (unsigned i = 0; i < BLOCKS; ++i) {
    if (!written[i])
      continue;
    uint32_t a = address(i);
    update_feed();
    if (stockfat_range(a, a + DF_SECTOR) != SF_FREE ||
        !drop_read(a, drop_window(), 20) || !mark(a, false) || !drop_erase(a))
      ok = false;
  }
  return ok;
}
