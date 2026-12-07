#include "updater.h"
#include "crc.h"

#include "check.h"

#include <stdlib.h>
#include <string.h>

/* ---- fake Flash: erased = 0xFF, writes counted, failures on request ---- */
static uint8_t flash[DS_MAX_SIZE];
static int erase_count, program_count, fail_program;
static uint32_t now;

static int fake_erase(void *ctx)
{
    (void)ctx;
    memset(flash, 0xFF, sizeof flash);
    erase_count++;
    return 0;
}

static int fake_program(void *ctx, uint32_t offset, const uint8_t *data, size_t n)
{
    (void)ctx;
    program_count++;
    if (fail_program)
        return -1;
    memcpy(flash + offset, data, n);
    return 0;
}

static uint32_t fake_now(void *ctx)
{
    (void)ctx;
    return now;
}

static const flash_ops_t ops = {fake_erase, fake_program, fake_now, NULL, flash};

/* ---- the Python-built dataset (868 bytes) ---- */
static uint8_t vec[DS_MAX_SIZE];
static uint32_t vec_len, vec_crc;

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void load_vector(void)
{
    FILE *f = fopen(VECTOR_DIR "/dataset_basic.bin", "rb");
    if (!f) {
        printf("cannot open dataset_basic.bin\n");
        exit(1);
    }
    vec_len = (uint32_t)fread(vec, 1, sizeof vec, f);
    fclose(f);
    vec_crc = get_u32(vec + 16);
}

/* ---- requests ---- */
static updater_t upd;
static uint8_t reply[FRAME_MAX];
static uint8_t seq;
static int playing;

/* Sends one request; returns the reply payload's first byte (the status). */
static int request(uint8_t cmd, const uint8_t *payload, uint16_t len)
{
    frame_t req = {cmd, ++seq, len, payload};
    size_t n = updater_handle(&upd, &req, playing, reply, sizeof reply);

    CHECK_INT(1, n >= FRAME_HEADER + 1 + 2);
    CHECK_INT(cmd | 0x80, reply[1]);
    CHECK_INT(seq, reply[2]);
    return reply[FRAME_HEADER];
}

static int start(uint32_t size, uint32_t crc)
{
    uint8_t p[8];
    put_u32(p, size);
    put_u32(p + 4, crc);
    return request(CMD_START_UPLOAD, p, sizeof p);
}

static int data(uint32_t offset, const uint8_t *bytes, uint32_t n)
{
    uint8_t p[4 + UPD_MAX_CHUNK + 1];
    put_u32(p, offset);
    memcpy(p + 4, bytes, n);
    return request(CMD_DATA, p, (uint16_t)(4 + n));
}

static int finish(void)
{
    return request(CMD_FINISH, NULL, 0);
}

/* Sends the body of `d` in 256-byte chunks from offset 32; returns the first non-OK status. */
static int send_body(const uint8_t *d, uint32_t size)
{
    for (uint32_t off = DS_HEADER_SIZE; off < size; off += UPD_MAX_CHUNK) {
        uint32_t n = size - off < UPD_MAX_CHUNK ? size - off : UPD_MAX_CHUNK;
        int st = data(off, d + off, n);
        if (st != ST_OK)
            return st;
    }
    return ST_OK;
}

/* Full §7.3 sequence; returns the FINISH status. */
static int upload(const uint8_t *d, uint32_t size)
{
    CHECK_INT(ST_OK, start(size, get_u32(d + 16)));
    CHECK_INT(ST_OK, send_body(d, size));
    CHECK_INT(ST_OK, data(0, d, DS_HEADER_SIZE));
    return finish();
}

/* Board with an erased dataset area, in ERROR. */
static void fresh_empty(void)
{
    memset(flash, 0xFF, sizeof flash);
    erase_count = program_count = fail_program = 0;
    playing = 0;
    now = 1000;
    updater_init(&upd, &ops);
}

/* Board holding the vector dataset, in IDLE. */
static void fresh_valid(void)
{
    fresh_empty();
    memcpy(flash, vec, vec_len);
    updater_init(&upd, &ops);
}

/* ---- tests ---- */

static void boots_into_error_when_empty(void)
{
    fresh_empty();
    CHECK_INT(DEV_ERROR, updater_state(&upd));
    CHECK_INT(1, updater_dataset(&upd) == NULL);
}

static void boots_into_idle_with_valid_dataset(void)
{
    fresh_valid();
    CHECK_INT(DEV_IDLE, updater_state(&upd));
    CHECK_INT(1, updater_dataset(&upd) != NULL);
}

/* Catches: anything in the §7.3 happy path, end to end. */
static void full_upload_succeeds(void)
{
    fresh_empty();
    CHECK_INT(ST_OK, upload(vec, vec_len));
    CHECK_INT(0, reply[FRAME_HEADER + 1]);          /* detail */
    CHECK_INT(DEV_IDLE, updater_state(&upd));
    CHECK_INT(1, erase_count);
    CHECK_INT(0, memcmp(flash, vec, vec_len));
    CHECK_INT(2, updater_dataset(&upd)->clip_count);
}

/* Catches: STATUS not reporting what the PC needs to compare datasets. */
static void status_reports_dataset_identity(void)
{
    fresh_valid();
    CHECK_INT(DEV_IDLE, request(CMD_STATUS, NULL, 0));
    CHECK_INT(DS_VALID, reply[FRAME_HEADER + 1]);
    CHECK_INT((long)vec_crc, (long)get_u32(reply + FRAME_HEADER + 2));
    CHECK_INT((long)vec_len, (long)get_u32(reply + FRAME_HEADER + 6));
    playing = 1;
    CHECK_INT(DEV_PLAYING, request(CMD_STATUS, NULL, 0));
}

/* Review Focus 5: a bad size must not destroy the stored dataset. */
static void start_rejects_bad_size_without_erasing(void)
{
    fresh_valid();
    CHECK_INT(ST_BAD_ARG, start(31, 0));
    CHECK_INT(ST_BAD_ARG, start(DS_MAX_SIZE + 1, 0));
    CHECK_INT(0, erase_count);
    CHECK_INT(DEV_IDLE, updater_state(&upd));
}

static void start_while_playing_is_busy(void)
{
    fresh_valid();
    playing = 1;
    CHECK_INT(ST_BUSY, start(vec_len, vec_crc));
    CHECK_INT(0, erase_count);
}

/* Catches: a resend after a lost erase reply erasing again or failing with BUSY. */
static void repeated_start_does_not_erase_again(void)
{
    fresh_empty();
    CHECK_INT(ST_OK, start(vec_len, vec_crc));
    CHECK_INT(ST_OK, start(vec_len, vec_crc));
    CHECK_INT(1, erase_count);
    CHECK_INT(ST_BUSY, start(vec_len + 4, vec_crc));   /* a different upload */
    CHECK_INT(ST_OK, data(32, vec + 32, 256));
    CHECK_INT(ST_BUSY, start(vec_len, vec_crc));       /* data already written */
}

/* Catches: a resent chunk (lost ACK) being written twice or refused. */
static void duplicate_chunk_is_acknowledged(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    CHECK_INT(ST_OK, data(32, vec + 32, 256));
    int writes = program_count;
    CHECK_INT(ST_OK, data(32, vec + 32, 256));
    CHECK_INT(writes, program_count);
    CHECK_INT(ST_OK, data(288, vec + 288, 256));       /* upload continues normally */
}

static void changed_duplicate_is_bad_arg(void)
{
    uint8_t changed[256];

    fresh_empty();
    start(vec_len, vec_crc);
    data(32, vec + 32, 256);
    memcpy(changed, vec + 32, 256);
    changed[10] ^= 1;
    CHECK_INT(ST_BAD_ARG, data(32, changed, 256));
    CHECK_INT(ST_BAD_ARG, data(32, vec + 32, 200));    /* same offset, other length */
    CHECK_INT(DEV_UPDATING, updater_state(&upd));
}

static void out_of_order_chunk_is_bad_arg(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    CHECK_INT(ST_BAD_ARG, data(288, vec + 288, 256));  /* skipped 32 */
    data(32, vec + 32, 256);
    CHECK_INT(ST_BAD_ARG, data(600, vec + 600, 256));
    CHECK_INT(ST_BAD_ARG, data(288, vec + 288, 0));     /* empty chunk */
}

static void header_before_body_is_bad_arg(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    data(32, vec + 32, 256);
    CHECK_INT(ST_BAD_ARG, data(0, vec, 32));
}

static void header_wrong_length_is_bad_arg(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    send_body(vec, vec_len);
    CHECK_INT(ST_BAD_ARG, data(0, vec, 28));
    CHECK_INT(ST_OK, data(0, vec, 32));
}

/* Catches: a chunk running past the announced size. */
static void chunk_past_total_size_is_bad_arg(void)
{
    fresh_empty();
    start(100, 0);                                      /* body is bytes 32..99 */
    CHECK_INT(ST_BAD_ARG, data(32, vec + 32, 256));
    CHECK_INT(ST_OK, data(32, vec + 32, 68));
}

static void finish_before_header_is_bad_state(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    send_body(vec, vec_len);
    CHECK_INT(ST_BAD_STATE, finish());
    CHECK_INT(DEV_UPDATING, updater_state(&upd));
}

/* Catches: a lost FINISH reply turning a good upload into a reported failure. */
static void finish_twice_returns_same_result(void)
{
    static uint8_t bad[DS_MAX_SIZE];

    fresh_empty();
    CHECK_INT(ST_OK, upload(vec, vec_len));
    CHECK_INT(ST_OK, finish());

    memcpy(bad, vec, vec_len);
    bad[700] ^= 1;                                      /* body no longer matches body_crc32 */
    CHECK_INT(ST_VERIFY_FAILED, upload(bad, vec_len));
    CHECK_INT(DS_ERR_BODY_CRC, reply[FRAME_HEADER + 1]);
    CHECK_INT(DEV_ERROR, updater_state(&upd));
    CHECK_INT(ST_VERIFY_FAILED, finish());
    CHECK_INT(DS_ERR_BODY_CRC, reply[FRAME_HEADER + 1]);
}

static void abort_leaves_error_and_empty(void)
{
    fresh_valid();
    start(vec_len, vec_crc);
    data(32, vec + 32, 256);
    CHECK_INT(ST_OK, request(CMD_ABORT, NULL, 0));
    CHECK_INT(DEV_ERROR, updater_state(&upd));
    request(CMD_STATUS, NULL, 0);
    CHECK_INT(DS_EMPTY, reply[FRAME_HEADER + 1]);
    CHECK_INT(ST_OK, request(CMD_ABORT, NULL, 0));      /* outside UPDATING: no effect */
}

/* Catches: a vanished PC leaving the board stuck in UPDATING. */
static void inactivity_timeout_enters_error(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    now += UPD_INACTIVITY_MS - 1;
    updater_poll(&upd);
    CHECK_INT(DEV_UPDATING, updater_state(&upd));
    data(32, vec + 32, 256);                            /* activity restarts the timer */
    now += UPD_INACTIVITY_MS - 1;
    updater_poll(&upd);
    CHECK_INT(DEV_UPDATING, updater_state(&upd));
    now += 2;
    updater_poll(&upd);
    CHECK_INT(DEV_ERROR, updater_state(&upd));
}

static void program_failure_reports_flash_error(void)
{
    fresh_empty();
    start(vec_len, vec_crc);
    fail_program = 1;
    CHECK_INT(ST_FLASH_ERROR, data(32, vec + 32, 256));
}

/* Catches: the PC being unable to reach the board in some state. */
static void status_and_ping_answer_in_every_state(void)
{
    fresh_empty();                                      /* ERROR */
    CHECK_INT(UPD_PROTOCOL_VERSION, request(CMD_PING, NULL, 0));
    CHECK_INT(0, memcmp(reply + FRAME_HEADER + 1, UPD_FW_VERSION, strlen(UPD_FW_VERSION)));
    CHECK_INT(DEV_ERROR, request(CMD_STATUS, NULL, 0));
    start(vec_len, vec_crc);                            /* UPDATING */
    CHECK_INT(UPD_PROTOCOL_VERSION, request(CMD_PING, NULL, 0));
    CHECK_INT(DEV_UPDATING, request(CMD_STATUS, NULL, 0));
}

static void unknown_command_is_reported(void)
{
    fresh_valid();
    CHECK_INT(ST_UNKNOWN_CMD, request(0x20, NULL, 0));
}

/* Review Focus 3: the smallest dataset (32-byte header only) uploads and validates. */
static void empty_dataset_upload(void)
{
    uint8_t hdr[DS_HEADER_SIZE];

    memcpy(hdr, vec, DS_HEADER_SIZE);
    put_u32(hdr + 8, DS_HEADER_SIZE);
    hdr[12] = hdr[13] = 0;
    put_u32(hdr + 16, 0);                               /* crc32 of nothing */
    put_u32(hdr + 28, crc32(hdr, 28));

    fresh_empty();
    CHECK_INT(ST_OK, start(DS_HEADER_SIZE, 0));
    CHECK_INT(ST_OK, data(0, hdr, DS_HEADER_SIZE));
    CHECK_INT(ST_OK, finish());
    CHECK_INT(DEV_IDLE, updater_state(&upd));
}

int main(void)
{
    load_vector();
    boots_into_error_when_empty();
    boots_into_idle_with_valid_dataset();
    full_upload_succeeds();
    status_reports_dataset_identity();
    start_rejects_bad_size_without_erasing();
    start_while_playing_is_busy();
    repeated_start_does_not_erase_again();
    duplicate_chunk_is_acknowledged();
    changed_duplicate_is_bad_arg();
    out_of_order_chunk_is_bad_arg();
    header_before_body_is_bad_arg();
    header_wrong_length_is_bad_arg();
    chunk_past_total_size_is_bad_arg();
    finish_before_header_is_bad_state();
    finish_twice_returns_same_result();
    abort_leaves_error_and_empty();
    inactivity_timeout_enters_error();
    program_failure_reports_flash_error();
    status_and_ping_answer_in_every_state();
    unknown_command_is_reported();
    empty_dataset_upload();

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all updater tests passed\n");
    return 0;
}
