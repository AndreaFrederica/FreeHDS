#include "image.h"

extern uint32_t crc32(uint32_t previous, const void *data, size_t length);

static uint32_t word_le(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

enum ubl_image_result ubl_image_check(const uint8_t *image, size_t length, uint32_t flash_base, uint32_t flash_limit,
                                      uint32_t sram_base, uint32_t sram_limit, uint32_t expected_crc) {
    if (!image || length < 8U || flash_base >= flash_limit || sram_base >= sram_limit || length > UINT32_MAX)
        return UBL_IMAGE_BAD_ARGUMENT;
    if ((uint32_t)length > flash_limit - flash_base)
        return UBL_IMAGE_BAD_RANGE;
    uint32_t sp = word_le(image);
    uint32_t reset = word_le(image + 4U);
    uint32_t reset_addr = reset & ~1U;
    if (sp <= sram_base || sp > sram_limit || (sp & 7U))
        return UBL_IMAGE_BAD_MSP;
    if (!(reset & 1U) || reset_addr < flash_base || reset_addr - flash_base >= length)
        return UBL_IMAGE_BAD_RESET;
    if (crc32(0, image, length) != expected_crc)
        return UBL_IMAGE_BAD_CRC;
    return UBL_IMAGE_OK;
}
