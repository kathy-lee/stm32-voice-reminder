/*
 * Board side of the UART protocol (M2 design §7): answers PING and STATUS and
 * runs dataset uploads into Flash sectors 6–7. Portable: Flash access comes
 * in through flash_ops_t, so every rule is tested on the PC with a fake Flash
 * (tests/host/test_updater.c) and the firmware supplies the HAL version.
 *
 * Call updater_handle() for each frame from the parser and send back the
 * reply it builds; call updater_poll() regularly for the inactivity timeout.
 */
#ifndef UPDATER_H
#define UPDATER_H

#include "dataset.h"
#include "frame.h"

#include <stddef.h>
#include <stdint.h>

#define UPD_PROTOCOL_VERSION 1u
#define UPD_INACTIVITY_MS 10000u
#define UPD_MAX_CHUNK 256u
#define UPD_FW_VERSION "vrclock-m2"

enum {
    CMD_PING = 0x01,
    CMD_STATUS = 0x02,
    CMD_START_UPLOAD = 0x10,
    CMD_DATA = 0x11,
    CMD_FINISH = 0x12,
    CMD_ABORT = 0x13,
};

enum {
    ST_OK = 0,
    ST_BUSY = 1,
    ST_BAD_STATE = 2,
    ST_BAD_ARG = 3,
    ST_FLASH_ERROR = 5,
    ST_VERIFY_FAILED = 6,
    ST_UNKNOWN_CMD = 7,
};

typedef enum {
    DEV_IDLE = 0,
    DEV_PLAYING = 1,    /* reported by STATUS only; the updater itself is IDLE then */
    DEV_UPDATING = 2,
    DEV_ERROR = 3,
} dev_state_t;

typedef struct {
    int (*erase)(void *ctx);                                                   /* sectors 6–7; 0 = ok */
    int (*program)(void *ctx, uint32_t offset, const uint8_t *data, size_t n); /* 0 = ok; increasing addresses */
    uint32_t (*now_ms)(void *ctx);
    void *ctx;
    const uint8_t *area;    /* the dataset area as readable memory, DS_MAX_SIZE bytes */
} flash_ops_t;

typedef struct {
    const flash_ops_t *ops;
    dev_state_t state;              /* IDLE, UPDATING or ERROR */
    dataset_t ds;
    ds_status_t ds_status;

    uint32_t up_size;               /* announced by START_UPLOAD */
    uint32_t up_crc;
    uint32_t next_offset;           /* next body byte expected */
    uint32_t last_offset;           /* last chunk written, for duplicate detection */
    uint32_t last_len;              /* 0 = none yet */
    uint8_t header_done;
    uint32_t last_activity_ms;

    uint8_t finish_valid;           /* result of the last FINISH, kept until START */
    uint8_t finish_status;
    uint8_t finish_detail;
} updater_t;

/* Reads the stored dataset: valid -> IDLE, empty or corrupt -> ERROR. */
void updater_init(updater_t *u, const flash_ops_t *ops);

/*
 * Handles one request frame; `playing` is 1 while the board plays a clip.
 * Builds the reply frame (cmd | 0x80, same seq) in `reply` and returns its
 * size, or 0 if `cap` is too small.
 */
size_t updater_handle(updater_t *u, const frame_t *req, int playing, uint8_t *reply, size_t cap);

/* Leaves UPDATING for ERROR after UPD_INACTIVITY_MS without a valid frame. */
void updater_poll(updater_t *u);

dev_state_t updater_state(const updater_t *u);

/* The stored dataset if it is valid and no upload is running, else NULL. */
const dataset_t *updater_dataset(const updater_t *u);

#endif
