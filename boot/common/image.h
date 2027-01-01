#ifndef UBL_IMAGE_H
#define UBL_IMAGE_H

#include <stddef.h>
#include <stdint.h>

enum ubl_image_result {
    UBL_IMAGE_OK = 0,
    UBL_IMAGE_BAD_ARGUMENT,
    UBL_IMAGE_BAD_RANGE,
    UBL_IMAGE_BAD_MSP,
    UBL_IMAGE_BAD_RESET,
    UBL_IMAGE_BAD_CRC
};

// Validate an in-memory image without touching hardware. Limits are half-open address ranges.
enum ubl_image_result ubl_image_check(const uint8_t *image, size_t length, uint32_t flash_base, uint32_t flash_limit,
                                      uint32_t sram_base, uint32_t sram_limit, uint32_t expected_crc);

#endif
