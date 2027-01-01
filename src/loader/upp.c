#include "upp.h"
#include "crc32.h"
#include <string.h>
struct section {
  uint32_t type, off, len, crc;
};
struct header {
  uint32_t crc;
  char ver[16], magic[12];
  struct section s[8];
  char model[40];
};
_Static_assert(sizeof(struct header) == 200, "header");
// One stream at a time. The update disk validates the file before replaying it
// for installation.
static struct {
  struct header h;
  uint32_t pos, total, part;
  unsigned slot;
} u;
static int header(void) {
  if (memcmp(u.h.magic, "UpgradePack", 12) || memcmp(u.h.ver, "V8.8.2", 7))
    return 0;
  if (memcmp(u.h.model, "HDS272S_1", 10) &&
      (memcmp(u.h.model, "HDS272_1", 9) || !u.h.s[0].type))
    return 0;
  unsigned end = 200;
  for (unsigned i = 0; i < 8; i++) {
    struct section s = u.h.s[i];
    if (!(s.type | s.off | s.len | s.crc))
      continue;
    if (s.type != 1 || (i != 0 && i != 4) || s.off != end || !s.len ||
        s.len > (i ? 460800 : 786432))
      return 0;
    end += s.len;
  }
  u.slot = u.h.s[0].type ? 0 : 4;
  return u.h.s[4].type == 1;
}
void upp_reset(void) { memset(&u, 0, sizeof u); }
int upp_feed(uint8_t *p, unsigned n,
             int (*sink)(unsigned, const void *, unsigned)) {
  static const uint8_t key[] = {148, 148, 144, 161, 145, 137, 145, 146};
  while (n) {
    struct section *s = &u.h.s[u.slot];
    unsigned left = u.pos < 200 ? 200 - u.pos : s->off + s->len - u.pos;
    if (!left)
      return 0;
    unsigned k = n < left ? n : left;
    for (unsigned i = 0; i < k; i++)
      p[i] -= key[(u.pos + i) & 7];
    if (u.pos < 200) {
      memcpy((uint8_t *)&u.h + u.pos, p, k);
      if (u.pos + k == 200) {
        if (!header())
          return 0;
        u.total = crc32(0, (uint8_t *)&u.h + 4, 196);
      }
    } else {
      u.total = crc32(u.total, p, k);
      u.part = crc32(u.part, p, k);
      if (!sink(u.slot, p, k))
        return 0;
      if (k == left) {
        if (u.part != s->crc)
          return 0;
        u.slot = 4;
        u.part = 0;
      }
    }
    u.pos += k;
    p += k;
    n -= k;
  }
  return 1;
}
int upp_finish(void) {
  return u.pos > 200 && u.pos == u.h.s[4].off + u.h.s[4].len &&
         u.total == u.h.crc;
}
