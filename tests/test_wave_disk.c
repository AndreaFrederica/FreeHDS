// Drive the real BOT and the FAT12 loader over an isolated NOR model.
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "wave_disk.h"
#include "usb_desc.h"
#include "dataflash.h"
#include "stockfat.h"
#include "gen.h"
#include "genuser.h"
#include "crc32.h"
#include "res.h"
static uint8_t snapshots[DF_ARB_END - DF_ARB_BASE];
static uint8_t flash[DF_AWG_END - DF_AWG_BASE], buf[512], block[512];
static bool live, claimed, cut, busy;
static unsigned loaded, speed;
static uint32_t now;
static struct df_info info = {.state=DF_READY};
const struct df_info *df_info(void) { return &info; }
enum stockfat stockfat_range(uint32_t from, uint32_t to) {
    assert(from == DF_AWG_BASE && to == DF_AWG_END);
    return claimed ? SF_USED : SF_FREE;
}
bool res_flash_may_write(void) { return !busy; }
bool res_wave_disk_may_write(void) { return !busy; }
static uint8_t *at(uint32_t a, size_t n) {
    if (a >= DF_ARB_BASE && a + n <= DF_ARB_END) return snapshots + (a - DF_ARB_BASE);
    assert(a >= DF_AWG_BASE && a < DF_AWG_END && n <= DF_AWG_END - a);
    return flash + a - DF_AWG_BASE;
}
void df_read(uint32_t a, void *p, size_t n) { memcpy(p, at(a,n), n); }
bool df_erase(uint32_t a) { assert(!(a % DF_SECTOR)); memset(at(a, DF_SECTOR), 255, DF_SECTOR); return true; }
bool df_program(uint32_t a, const void *p, size_t n) {
    if (cut && n == 12) return false;
    memcpy(at(a,n), p, n);
    return true;
}
static bool has_runs;
bool gen_runs_supported(void) { return has_runs; }
bool gen_is_on(void) { return live; }
int gen_lent(void) { return 0; }
bool gen_set_srate(double r) { speed = (unsigned)r; return true; }
void gen_user_loaded(void) { loaded++; }
bool gen_load(enum gen_shape s, bool on) { assert(!on && s == GEN_ARB); return true; }
static void transfer(unsigned lba, unsigned n, uint8_t *p, bool write) {
    uint8_t cb[31] = {'U','S','B','C'}, packet[64];
    cb[9] = 2*n; cb[12] = write ? 0 : 128; cb[13] = 1; cb[14] = 10;
    cb[15] = write ? 0x2a : 0x28; cb[20] = lba; cb[23] = n;
    assert(msc_wants_out());
    msc_out(cb,31);
    msc_poll(++now, true);
    unsigned step = write ? USBD_MPS_MSC_OUT : USBD_MPS_MSC_IN;
    for (unsigned i=0; i<n*512; i+=step) {
        if (write) { assert(msc_wants_out()); msc_out(p+i,step); }
        else assert(msc_in(p+i) == (int)step);
        msc_poll(++now, true);
    }
    assert(msc_in(packet) == 13 && !packet[12] && !packet[8] && !packet[9]);
}
int main(int argc, char **argv) {
    memset(flash, 255, sizeof flash);
    msc_init(&wave_disk_ops, buf);
    msc_wave_disk(&wave_disk_ops, wave_disk_write);
    claimed = true;
    assert(!wave_disk_write(7, block));
    claimed = false;
    transfer(0,1,block,false);
    assert(block[510] == 85 && block[511] == 170 && block[19] == 196);
    if (argc > 1) {
        FILE *fp = fopen(argv[1], argc == 2 ? "wb" : "rb");
        assert(fp);
        for (unsigned i=0; i<196; i++) {
            if (argc == 2) { transfer(i,1,block,false); assert(fwrite(block,1,512,fp)==512); }
            else { assert(fread(block,1,512,fp)==512); transfer(i,1,block,true); }
        }
        fclose(fp);
        if (argc > 2) assert(wave_disk_load(0) && genuser_points() == 1024 && speed == 1024000);
        return 0;
    }
    // A fragmented two-cluster file, table data at LBAs 7 and 9.
    uint8_t fat[1024];
    transfer(1,2,fat,false);
    fat[3]=4; fat[6]=255; fat[7]=15;
    memcpy(fat+512,fat,512);
    transfer(1,2,fat,true);
    transfer(3,1,block,false);
    memcpy(block+32,"WAVE0   AWG",11); block[58]=2; block[60]=12; block[61]=2;
    transfer(3,1,block,true);
    uint8_t file[1024] = {'A','W','G','1',0,0,1};
    file[14]=255; file[15]=15;
    uint32_t checksum=crc32(crc32(0,file,8),file+12,512);
    memcpy(file+8,&checksum,4);
    transfer(7,1,file,true); transfer(9,1,file+512,true);
    wave_disk_reset();
    live = true; assert(!wave_disk_load(0)); live = false;
    assert(wave_disk_load(0) && speed == 65536 && loaded == 1 && genuser_source() == GENUSER_FILE);
    assert(genuser_points() == 256 && genuser_entry(genuser_codes(),256,16) == 8192);
    assert(genuser_entry(genuser_codes(),256,32) == 16383);
    assert(!wave_disk_load(1) && !wave_disk_load(10));
    cut = true; assert(!wave_disk_write(7,block)); cut = false;
    transfer(7,1,block,false); assert(!memcmp(block,file,512));
    busy = true; assert(!wave_disk_write(3,block)); busy = false;
    assert(!wave_disk_write(196,block) && !wave_disk_write(UINT32_MAX,block));
    file[16] ^= 1; transfer(7,1,file,true);
    assert(!wave_disk_load(0) && loaded == 1 && genuser_codes()[1] == 4095);
    // A full 8192-point AWG2 occupies 33 clusters, including a partial final cluster.
    static uint8_t direct[33 * 512] = {'A','W','G','2',0,0,1};
    for (unsigned i = 0; i < 8192; i++) {
        direct[12 + 2*i] = i & 255;
        direct[13 + 2*i] = (i >> 8) & 15;
    }
    checksum = crc32(crc32(0, direct, 8), direct + 12, 16384);
    memcpy(direct + 8, &checksum, 4);
    memset(fat + 3, 0, 509);
    for (unsigned i = 2; i <= 34; i++) {
        unsigned value = i == 34 ? 4095 : i + 1, off = i * 3 / 2;
        if (i & 1) value <<= 4;
        fat[off] |= value;
        fat[off + 1] |= value >> 8;
    }
    memcpy(fat + 512, fat, 512);
    transfer(1,2,fat,true);
    transfer(3,1,block,false);
    block[61] = 64;
    transfer(3,1,block,true);
    transfer(7,33,direct,true);
    assert(wave_disk_load(0) && genuser_points() == 8192 && !genuser_linear());
    for (unsigned i = 0; i < 8192; i++)
        assert(genuser_entry(genuser_codes(),8192,i) == ((i % 4096) * 16383 + 2047) / 4095);
    direct[12] ^= 1;
    transfer(7,1,direct,true);
    assert(!wave_disk_load(0));
    uint8_t first;
    genuser_read(0, &first, 1);
    assert(!first && genuser_points() == 8192);
    direct[3] = '3';
    direct[12] ^= 1;
    checksum = crc32(crc32(0, direct, 8), direct + 12, 16384);
    memcpy(direct + 8, &checksum, 4);
    transfer(7,1,direct,true);
    assert(!wave_disk_load(0) && !genuser_runs());
    has_runs = true;
    assert(wave_disk_load(0) && genuser_runs());
    assert(genuser_ticks() == 2U * 2048 * 2049);
    assert(genuser_entry(genuser_codes(),8192,8191) == 4095);
    puts("AWG disk OK");
}
