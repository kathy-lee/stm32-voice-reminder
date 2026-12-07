/*
 * UART frames (M2 design §7.1), shared by the firmware and the host tests.
 * The PC twin is tools/vrclock/protocol.py.
 *
 *   0xA5 | cmd | seq | len (u16 LE) | payload[len] | crc16 (u16 LE)
 *
 * crc16 is CRC-16/CCITT-FALSE over cmd, seq, len and payload. Frame
 * boundaries come from `len`; 0xA5 is only searched for between frames or
 * while resynchronising, so 0xA5 inside a frame is ordinary data.
 */
#ifndef FRAME_H
#define FRAME_H

#include <stddef.h>
#include <stdint.h>

#define FRAME_SOF 0xA5u
#define FRAME_HEADER 5u
#define FRAME_MAX_PAYLOAD 512u
#define FRAME_MAX (FRAME_HEADER + FRAME_MAX_PAYLOAD + 2u)   /* 519 */
#define FRAME_GAP_MS 100u

typedef struct {
    uint8_t cmd;
    uint8_t seq;
    uint16_t len;
    const uint8_t *payload;     /* points into the parser; valid until its next push */
} frame_t;

typedef struct {
    uint8_t buf[FRAME_MAX];
    size_t fill;        /* bytes of the current candidate frame in buf */
    size_t emitted;     /* bytes of a frame returned by the last push, dropped on the next */
    uint32_t last_ms;   /* arrival time of the last byte */
} frame_parser_t;

void frame_parser_init(frame_parser_t *p);

/*
 * Feeds one received byte that arrived at `now_ms`. Returns 1 and fills
 * `*out` when it completes a frame with a valid CRC, otherwise 0. Bad CRC,
 * len > FRAME_MAX_PAYLOAD and gaps over FRAME_GAP_MS inside a frame drop the
 * candidate silently; the search for 0xA5 then restarts at the byte after
 * the rejected start byte.
 */
int frame_parser_push(frame_parser_t *p, uint8_t byte, uint32_t now_ms, frame_t *out);

/* Writes a complete frame to `out`; returns its size, or 0 if `cap` or `len` is too large. */
size_t frame_build(uint8_t *out, size_t cap, uint8_t cmd, uint8_t seq,
                   const uint8_t *payload, uint16_t len);

#endif
