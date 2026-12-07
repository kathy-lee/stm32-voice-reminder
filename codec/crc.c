#include "crc.h"

/*
 * CRC-32/IEEE of `len` bytes at `data`, as used for the dataset header and
 * body. Reflected algorithm: bytes enter at the low end and the reversed
 * polynomial 0xEDB88320 is applied once per bit. Starts from 0xFFFFFFFF and
 * inverts the result, so it equals Python's zlib.crc32(). Returns 0 for
 * len == 0.
 */
uint32_t crc32(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xFFFFFFFFu;

    while (len--) {
        crc ^= *p++;
        /* 0u - (crc & 1u) is all ones when the low bit is set, else 0:
         * XOR in the polynomial only for a 1 bit, without a branch. */
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}

/*
 * CRC-16/CCITT-FALSE of `len` bytes at `data`, as used for UART frames.
 * Not reflected: each byte enters at the high end and polynomial 0x1021 is
 * applied once per bit. Starts from 0xFFFF with no final XOR, so it returns
 * 0xFFFF for len == 0.
 */
uint16_t crc16_ccitt(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint16_t crc = 0xFFFFu;

    while (len--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}
