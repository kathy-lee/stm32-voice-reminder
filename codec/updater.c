#include "updater.h"

#include <string.h>

static uint32_t get_u32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* Re-reads Flash and enters IDLE (valid dataset) or ERROR. */
static void settle(updater_t *u)
{
    u->ds_status = dataset_open(&u->ds, u->ops->area, DS_MAX_SIZE, NULL);
    u->state = u->ds_status == DS_VALID ? DEV_IDLE : DEV_ERROR;
}

void updater_init(updater_t *u, const flash_ops_t *ops)
{
    memset(u, 0, sizeof *u);
    u->ops = ops;
    settle(u);
}

dev_state_t updater_state(const updater_t *u)
{
    return u->state;
}

const dataset_t *updater_dataset(const updater_t *u)
{
    return u->state != DEV_UPDATING && u->ds_status == DS_VALID ? &u->ds : NULL;
}

void updater_poll(updater_t *u)
{
    if (u->state == DEV_UPDATING &&
        u->ops->now_ms(u->ops->ctx) - u->last_activity_ms > UPD_INACTIVITY_MS)
        settle(u);
}

static uint8_t start_upload(updater_t *u, const frame_t *req, int playing)
{
    if (req->len != 8)
        return ST_BAD_ARG;
    uint32_t size = get_u32(req->payload), crc = get_u32(req->payload + 4);

    if (u->state == DEV_UPDATING) {
        /* A resend after a lost erase reply: same upload, nothing written yet. */
        if (size == u->up_size && crc == u->up_crc && u->last_len == 0 && !u->header_done)
            return ST_OK;
        return ST_BUSY;
    }
    if (playing)
        return ST_BUSY;
    if (size < DS_HEADER_SIZE || size > DS_MAX_SIZE)
        return ST_BAD_ARG;

    u->finish_valid = 0;
    if (u->ops->erase(u->ops->ctx) != 0) {
        settle(u);
        return ST_FLASH_ERROR;
    }
    u->state = DEV_UPDATING;
    u->up_size = size;
    u->up_crc = crc;
    u->next_offset = DS_HEADER_SIZE;
    u->last_offset = 0;
    u->last_len = 0;
    u->header_done = 0;
    return ST_OK;
}

static uint8_t write_chunk(updater_t *u, uint32_t offset, const uint8_t *bytes, uint32_t n)
{
    if (u->ops->program(u->ops->ctx, offset, bytes, n) != 0 ||
        memcmp(u->ops->area + offset, bytes, n) != 0)
        return ST_FLASH_ERROR;
    u->last_offset = offset;
    u->last_len = n;
    return ST_OK;
}

static uint8_t data(updater_t *u, const frame_t *req)
{
    if (u->state != DEV_UPDATING)
        return ST_BAD_STATE;
    if (req->len < 5 || req->len > 4 + UPD_MAX_CHUNK)
        return ST_BAD_ARG;
    uint32_t offset = get_u32(req->payload), n = req->len - 4u;
    const uint8_t *bytes = req->payload + 4;

    /* A resend of the last chunk (lost ACK): accept only if identical to Flash. */
    if (u->last_len != 0 && offset == u->last_offset) {
        if (n == u->last_len && memcmp(u->ops->area + offset, bytes, n) == 0)
            return ST_OK;
        return ST_BAD_ARG;
    }
    if (u->header_done)
        return ST_BAD_ARG;

    if (offset == 0) {
        /* Header last, exactly 32 bytes, only once the whole body is written. */
        if (n != DS_HEADER_SIZE || u->next_offset != u->up_size)
            return ST_BAD_ARG;
        uint8_t st = write_chunk(u, 0, bytes, n);
        if (st == ST_OK)
            u->header_done = 1;
        return st;
    }
    if (offset != u->next_offset || n > u->up_size - offset)
        return ST_BAD_ARG;
    uint8_t st = write_chunk(u, offset, bytes, n);
    if (st == ST_OK)
        u->next_offset += n;
    return st;
}

static void finish(updater_t *u, uint8_t *status, uint8_t *detail)
{
    if (u->finish_valid) {
        *status = u->finish_status;
        *detail = u->finish_detail;
        return;
    }
    *detail = DS_OK;
    if (u->state != DEV_UPDATING || !u->header_done) {
        *status = ST_BAD_STATE;
        return;
    }

    ds_error_t err;
    ds_status_t st = dataset_open(&u->ds, u->ops->area, DS_MAX_SIZE, &err);
    /* The stored dataset must also be the one START_UPLOAD announced. */
    if (st == DS_VALID && u->ds.total_size != u->up_size) {
        st = DS_CORRUPT;
        err = DS_ERR_TOTAL_SIZE;
    } else if (st == DS_VALID && u->ds.body_crc32 != u->up_crc) {
        st = DS_CORRUPT;
        err = DS_ERR_BODY_CRC;
    }
    settle(u);
    if (st != DS_VALID)
        u->state = DEV_ERROR;

    *status = st == DS_VALID ? ST_OK : ST_VERIFY_FAILED;
    *detail = (uint8_t)err;
    u->finish_valid = 1;
    u->finish_status = *status;
    u->finish_detail = *detail;
}

size_t updater_handle(updater_t *u, const frame_t *req, int playing, uint8_t *reply, size_t cap)
{
    uint8_t out[1 + sizeof UPD_FW_VERSION];
    uint16_t n = 1;

    switch (req->cmd) {
    case CMD_PING:
        out[0] = UPD_PROTOCOL_VERSION;
        memcpy(out + 1, UPD_FW_VERSION, sizeof UPD_FW_VERSION - 1);
        n = sizeof UPD_FW_VERSION;
        break;
    case CMD_STATUS: {
        int valid = u->state != DEV_UPDATING && u->ds_status == DS_VALID;
        out[0] = (uint8_t)(u->state == DEV_IDLE && playing ? DEV_PLAYING : u->state);
        out[1] = (uint8_t)u->ds_status;
        put_u32(out + 2, valid ? u->ds.body_crc32 : 0);
        put_u32(out + 6, valid ? u->ds.total_size : 0);
        n = 10;
        break;
    }
    case CMD_START_UPLOAD:
        out[0] = start_upload(u, req, playing);
        break;
    case CMD_DATA:
        out[0] = data(u, req);
        break;
    case CMD_FINISH:
        finish(u, &out[0], &out[1]);
        n = 2;
        break;
    case CMD_ABORT:
        if (u->state == DEV_UPDATING) {
            settle(u);
            u->state = DEV_ERROR;   /* the old dataset was erased at START_UPLOAD */
        }
        out[0] = ST_OK;
        break;
    default:
        out[0] = ST_UNKNOWN_CMD;
        break;
    }

    /* Inactivity counts from the end of the work just done (erase, program, check). */
    if (u->state == DEV_UPDATING)
        u->last_activity_ms = u->ops->now_ms(u->ops->ctx);
    return frame_build(reply, cap, (uint8_t)(req->cmd | 0x80u), req->seq, out, n);
}
