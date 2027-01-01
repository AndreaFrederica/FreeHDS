#ifndef UBL_TRANSACTION_H
#define UBL_TRANSACTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UBL_TXN_RECORD_SIZE 52U
#define UBL_TXN_COMMIT 0x54494D43U /* CMIT, little endian */

enum ubl_txn_state { UBL_TXN_NORMAL = 0, UBL_TXN_INSTALL = 1, UBL_TXN_TRYING = 2, UBL_TXN_ROLLBACK = 3 };

enum ubl_image_type { UBL_IMAGE_NONE = 0, UBL_IMAGE_LOADER = 1, UBL_IMAGE_APP = 2, UBL_IMAGE_FPGA = 3 };

struct ubl_record {
    uint32_t sequence;
    enum ubl_txn_state state;
    enum ubl_image_type type;
    uint32_t target;
    uint32_t length;
    uint32_t image_crc;
    uint32_t backup_offset;
    uint32_t backup_length;
    uint32_t backup_crc;
};

struct ubl_txn_io {
    void *context;
    uint32_t sector[2];
    uint32_t sector_size;
    bool (*read)(void *context, uint32_t address, void *dst, size_t length);
    bool (*erase)(void *context, uint32_t address, uint32_t length);
    bool (*program)(void *context, uint32_t address, const void *src, size_t length);
};

struct ubl_txn_snapshot {
    bool valid;
    unsigned sector;
    struct ubl_record record;
};

// Read both copies. A torn or corrupt copy is ignored. Sequence ordering is wrap-safe. Conflicting ties fail closed.
bool ubl_txn_load(const struct ubl_txn_io *io, struct ubl_txn_snapshot *out);
// Replaces only the older/inactive copy. The commit word is programmed last.
bool ubl_txn_store(const struct ubl_txn_io *io, const struct ubl_record *record);
// Validates invariants shared by the host model and embedded recovery code.
bool ubl_record_valid(const struct ubl_record *record);

#endif
