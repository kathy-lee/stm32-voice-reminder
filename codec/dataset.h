/*
 * Dataset format v1: clips and alarm records stored in Flash sectors 6–7,
 * shared by the firmware and the host tests. The PC twin is
 * tools/vrclock/dataset.py; the layout is fixed by the M2 design §6.
 *
 *   header (32 B) | clip directory (16 B each) | alarm records (12 B each) | audio
 *
 * All fields are little-endian and read byte by byte, so the area may sit at
 * any address (Flash on the board, a buffer in the tests).
 */
#ifndef DATASET_H
#define DATASET_H

#include <stddef.h>
#include <stdint.h>

#define DS_HEADER_SIZE 32u
#define DS_DIR_ENTRY_SIZE 16u
#define DS_ALARM_SIZE 12u
#define DS_MAX_SIZE 262144u
#define DS_MAX_CLIPS 6u
#define DS_MAX_ALARMS 6u

typedef enum {
    DS_EMPTY = 0,   /* header all 0xFF: nothing stored, or upload not finished */
    DS_VALID = 1,
    DS_CORRUPT = 2,
} ds_status_t;

/* Which check failed; also the FINISH detail code on the wire. */
typedef enum {
    DS_OK = 0,
    DS_ERR_MAGIC,
    DS_ERR_VERSION,
    DS_ERR_HEADER_SIZE,
    DS_ERR_HEADER_CRC,
    DS_ERR_TOTAL_SIZE,
    DS_ERR_COUNTS,
    DS_ERR_TABLES,
    DS_ERR_CLIP,
    DS_ERR_CLIP_RANGE,
    DS_ERR_ALARM,
    DS_ERR_BODY_CRC,
} ds_error_t;

typedef struct {
    const uint8_t *base;
    uint32_t total_size;
    uint32_t body_crc32;
    uint8_t clip_count;     /* 0 unless the dataset is valid */
    uint8_t alarm_count;    /* 0 unless the dataset is valid */
} dataset_t;

/* repeat: 0 once, 1 daily, 2 weekdays, 3 selected days (days bit 0 = Monday) */
typedef struct {
    uint8_t enabled;
    uint8_t repeat;
    uint8_t days;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t clip_id;
    uint16_t year;
} ds_alarm_t;

/*
 * Classifies the dataset at `area` (`area_size` bytes readable) in the order
 * of the M2 design §6.5: empty, then the header checks, tables, clips and
 * payload rule, alarms, and the body CRC last. Fills `ds` and, if `err` is
 * not NULL, the first failed check (DS_OK when empty or valid).
 */
ds_status_t dataset_open(dataset_t *ds, const uint8_t *area, size_t area_size, ds_error_t *err);

/* Clip `i` of a valid dataset: sets `*data` and `*len`; returns 1, or 0 if out of range. */
int dataset_clip(const dataset_t *ds, unsigned i, const uint8_t **data, uint32_t *len);

/* Alarm record `i` of a valid dataset; returns 1, or 0 if out of range. */
int dataset_alarm(const dataset_t *ds, unsigned i, ds_alarm_t *out);

#endif
