// The arbitrary waveform a host loads (OpenOSC's SOURce:ARBitrary:DATA, its docs/AWG.md): codes 0-4095, staged by one
// owner at a time and checked whole before they replace the table in force. File imports use the same banks. Hardware-free (test_genuser.c).
#ifndef GENUSER_H
#define GENUSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Full uses up to 8192 direct points. At 20 MS/s an 8192-point table gives at least 6 DAC clocks per entry
// (125 MHz), and 2 points repeat at 10 MHz, the square's limit (gen.h). docs/scpi.md "Arbitrary waveform".
#define GENUSER_POINTS_MIN 2U
#define GENUSER_RAM_POINTS 1024U
#ifdef LONG_AWG
#define GENUSER_POINTS_MAX GENUSER_TABLE_LEN
#else
#define GENUSER_POINTS_MAX GENUSER_RAM_POINTS
#endif
#define GENUSER_CODE_MAX 4095U
#define GENUSER_RATE_MIN 1UL
#define GENUSER_RATE_MAX 20000000UL
#define GENUSER_RATE_DEFAULT 1024000UL  // OpenOSC's: 1024 points repeat at 1 kHz
#define GENUSER_TABLE_LEN 8192U         // the DDS table's entries

enum genuser_source { GENUSER_NONE, GENUSER_FILE, GENUSER_REMOTE };  // OpenOSC's NONE, FILE, REM

// A block of BYTES announced by OWNER: 0, -223 (odd, or fewer or more points than allowed) or -200 (another owner's
// block is being staged). Its bytes follow in order (little-endian int16 codes); end() after the last one.
int genuser_begin(const void *owner, uint32_t bytes);
void genuser_data(const void *owner, const uint8_t *p, size_t n);
// The block is whole: 0 and it is the table in force, or -222 (a code below 0 or above 4095) and the old one stays
int genuser_end(const void *owner);
void genuser_abort(const void *owner);  // cut short: the old table stays

unsigned genuser_points(void);           // of the table in force, 0: none
// Short records reside in RAM. Long records keep 512 min/max pairs there for the UI.
const uint16_t *genuser_codes(void);
#ifdef LONG_AWG
void genuser_read(unsigned offset, void *dst, unsigned bytes);
#endif
uint32_t genuser_revision(void);         // moves with every table taken
void genuser_mark_file(unsigned slot, bool interpolate);
bool genuser_linear(void);
// AWG3 stores pairs of {12-bit code, duration minus one}. Points counts stored words.
void genuser_mark_runs(void);
unsigned genuser_ticks(void);
bool genuser_runs(void);
const uint16_t *genuser_preview(uint16_t *count);
unsigned genuser_file(void);  // 1..10 for WAVE0..9, zero for a remote table
enum genuser_source genuser_source(void);
bool genuser_rate_ok(double sps);        // whole S/s from GENUSER_RATE_MIN to GENUSER_RATE_MAX

// AWG3 emits level/count pairs in the first N entries. Other formats fill the table.
// AWG1 uses periodic linear interpolation. AWG2 and remote tables hold each point.
// DDS table entry I (of GENUSER_TABLE_LEN, 14-bit) for N codes: each code held for its share of the period (step and
// hold, as OpenOSC's DAC plays one code a sample), 0 -> 0 and 4095 -> 0x3FFF
uint16_t genuser_entry(const uint16_t *codes, unsigned n, unsigned i);

#endif
