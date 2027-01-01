#pragma once
#include <stdint.h>

// Reset before each pass. Feed consumes a writable chunk in place and calls
// sink for each payload fragment (0 = FPGA, 4 = MCU). Abort on a zero return.
// Check upp_finish after the final chunk before accepting the package.
void upp_reset(void);
int upp_feed(uint8_t *data, unsigned size,
             int (*sink)(unsigned, const void *, unsigned));
int upp_finish(void);
