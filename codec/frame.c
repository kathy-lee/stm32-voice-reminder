#include "frame.h"
#include "crc.h"

#include <string.h>

void frame_parser_init(frame_parser_t *p)
{
    memset(p, 0, sizeof *p);
}

/* Drops the first `n` bytes, then everything up to the next 0xA5. */
static void discard(frame_parser_t *p, size_t n)
{
    while (n < p->fill && p->buf[n] != FRAME_SOF)
        n++;
    memmove(p->buf, p->buf + n, p->fill - n);
    p->fill -= n;
}

static uint16_t get_u16(const uint8_t *b)
{
    return (uint16_t)(b[0] | b[1] << 8);
}

/*
 * Looks for a complete valid frame at the start of buf. A rejected
 * candidate is cut at its start byte only (not at its claimed length), and
 * the remaining bytes are searched again: they may hold the real frame.
 */
static int scan(frame_parser_t *p, frame_t *out)
{
    while (p->fill >= FRAME_HEADER) {
        uint16_t len = get_u16(p->buf + 3);
        size_t need = FRAME_HEADER + len + 2u;

        if (len > FRAME_MAX_PAYLOAD) {
            discard(p, 1);
            continue;
        }
        if (p->fill < need)
            return 0;
        if (crc16_ccitt(p->buf + 1, FRAME_HEADER - 1u + len) != get_u16(p->buf + FRAME_HEADER + len)) {
            discard(p, 1);
            continue;
        }
        out->cmd = p->buf[1];
        out->seq = p->buf[2];
        out->len = len;
        out->payload = p->buf + FRAME_HEADER;
        p->emitted = need;
        return 1;
    }
    return 0;
}

int frame_parser_push(frame_parser_t *p, uint8_t byte, uint32_t now_ms, frame_t *out)
{
    /* The frame returned last time stays readable until now. */
    if (p->emitted) {
        discard(p, p->emitted);
        p->emitted = 0;
    }
    /* Every buffered byte precedes the gap, so no frame starting there can be valid. */
    if (p->fill > 0 && now_ms - p->last_ms > FRAME_GAP_MS)
        p->fill = 0;
    p->last_ms = now_ms;

    if (p->fill == 0 && byte != FRAME_SOF)
        return 0;
    p->buf[p->fill++] = byte;
    return scan(p, out);
}

size_t frame_build(uint8_t *out, size_t cap, uint8_t cmd, uint8_t seq,
                   const uint8_t *payload, uint16_t len)
{
    size_t n = FRAME_HEADER + len + 2u;

    if (len > FRAME_MAX_PAYLOAD || cap < n)
        return 0;
    out[0] = FRAME_SOF;
    out[1] = cmd;
    out[2] = seq;
    out[3] = (uint8_t)len;
    out[4] = (uint8_t)(len >> 8);
    if (len)
        memcpy(out + FRAME_HEADER, payload, len);
    uint16_t crc = crc16_ccitt(out + 1, FRAME_HEADER - 1u + len);
    out[FRAME_HEADER + len] = (uint8_t)crc;
    out[FRAME_HEADER + len + 1] = (uint8_t)(crc >> 8);
    return n;
}
