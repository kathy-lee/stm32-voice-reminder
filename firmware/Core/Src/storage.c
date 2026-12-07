#include "storage.h"

#include "main.h"

#include <string.h>

/*
 * Erases sectors 6 and 7 (128 KiB each, about 1-2 s each). The CPU stalls
 * on instruction fetch meanwhile, so interrupts are delayed; the caller
 * makes sure no audio is playing. HAL_FLASHEx_Erase flushes the Flash caches.
 */
static int erase(void *ctx)
{
    FLASH_EraseInitTypeDef e = {0};
    uint32_t bad_sector = 0;

    (void)ctx;
    e.TypeErase = FLASH_TYPEERASE_SECTORS;
    e.Sector = FLASH_SECTOR_6;
    e.NbSectors = 2;
    e.VoltageRange = FLASH_VOLTAGE_RANGE_3;     /* 2.7-3.6 V: 32-bit parallelism */

    HAL_FLASH_Unlock();
    HAL_StatusTypeDef st = HAL_FLASHEx_Erase(&e, &bad_sector);
    HAL_FLASH_Lock();
    return st == HAL_OK ? 0 : -1;
}

/*
 * Programs `n` bytes at dataset `offset` in increasing address order:
 * 32-bit words where aligned, single bytes otherwise. The dataset header is
 * therefore written word by word with header_crc32 last (M2 design section 7.3).
 */
static int program(void *ctx, uint32_t offset, const uint8_t *data, size_t n)
{
    uint32_t addr = STORAGE_DATASET_ADDR + offset;
    HAL_StatusTypeDef st = HAL_OK;

    (void)ctx;
    HAL_FLASH_Unlock();
    for (size_t i = 0; i < n && st == HAL_OK;) {
        if ((addr + i) % 4u == 0 && n - i >= 4) {
            uint32_t word;
            memcpy(&word, data + i, 4);         /* little-endian, like the dataset */
            st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr + i, word);
            i += 4;
        } else {
            st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_BYTE, addr + i, data[i]);
            i += 1;
        }
    }
    HAL_FLASH_Lock();

    /* Polling HAL_FLASH_Program does not flush the data cache: drop any line
     * read before programming, so the read-back compare sees the new bytes. */
    __HAL_FLASH_DATA_CACHE_DISABLE();
    __HAL_FLASH_DATA_CACHE_RESET();
    __HAL_FLASH_DATA_CACHE_ENABLE();
    return st == HAL_OK ? 0 : -1;
}

static uint32_t now_ms(void *ctx)
{
    (void)ctx;
    return HAL_GetTick();
}

void storage_get_ops(flash_ops_t *ops)
{
    ops->erase = erase;
    ops->program = program;
    ops->now_ms = now_ms;
    ops->ctx = NULL;
    ops->area = (const uint8_t *)STORAGE_DATASET_ADDR;
}
