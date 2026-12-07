/*
 * Flash access for the dataset area (sectors 6-7, 0x08040000, 256 KiB),
 * in the form the portable upload handler expects (codec/updater.h).
 */
#ifndef STORAGE_H
#define STORAGE_H

#include "updater.h"

#define STORAGE_DATASET_ADDR 0x08040000u

/* Fills `ops` with the HAL erase/program functions and the dataset address. */
void storage_get_ops(flash_ops_t *ops);

#endif
