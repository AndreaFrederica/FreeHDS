// Stage 1 disk mode only. The SPI1 journal driver never addresses SPI0.
#include "loader/drop.h"
#include "spi_hw.h"
#include <string.h>
#define DROP_SPI0
#define B spi_hw_bus
#define select_bus B.select
#define NOR_FIRST DF_MLOG_BASE
#define NOR_LIMIT DF_MLOG_END
#include "nor_io.inc"

bool drop_storage(void) {
  spi_hw_init();
  fault = false;
  if (cmd(5) == 255 || !wait_ready())
    return false;
  select_bus(true);
  B.xfer(0x9f);
  unsigned id = 0;
  for (int i = 0; i < 3; ++i)
    id = id * 256 + B.xfer(255);
  select_bus(false);
  return id == DF_JEDEC_GD || id == DF_JEDEC_MX;
}
bool drop_read(uint32_t a, void *p, unsigned n) {
  return !fault && rd(NULL, a, p, n);
}
bool drop_program(uint32_t a, const void *p, unsigned n) {
  return !fault && program(NULL, a, p, n);
}
bool drop_erase(uint32_t a) { return !fault && erase(NULL, a, DF_SECTOR); }
