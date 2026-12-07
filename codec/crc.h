/*
 * Checksums shared by the firmware, the host tests and (as Python twins) the
 * PC tool.
 *
 * crc32():       CRC-32/IEEE (reflected, poly 0xEDB88320, init and final
 *                XOR 0xFFFFFFFF), identical to Python's zlib.crc32. Used for
 *                the dataset header and body.
 * crc16_ccitt(): CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, not
 *                reflected, no final XOR). Used for UART frames.
 *
 * Both are bitwise (no table) to keep Flash use small.
 */
#ifndef CRC_H
#define CRC_H

#include <stddef.h>
#include <stdint.h>

uint32_t crc32(const void *data, size_t len);
uint16_t crc16_ccitt(const void *data, size_t len);

#endif
