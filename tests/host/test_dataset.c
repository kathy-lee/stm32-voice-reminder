#include "dataset.h"
#include "crc.h"

#include "check.h"

#include <stdlib.h>
#include <string.h>

/*
 * tests/vectors/dataset_basic.bin, written by tools/make_dataset_vectors.py:
 * clip 0 at offset 100 (512 B), clip 1 at 612 (256 B), alarms from byte 64,
 * total_size 868.
 */
#define CLIP0_ENTRY (DS_HEADER_SIZE)
#define CLIP1_ENTRY (DS_HEADER_SIZE + DS_DIR_ENTRY_SIZE)
#define ALARM0 64u

static uint8_t area[DS_MAX_SIZE];
static size_t vector_len;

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

/* Fresh erased area holding the Python-built vector. */
static void load_vector(void)
{
    memset(area, 0xFF, sizeof area);
    FILE *f = fopen(VECTOR_DIR "/dataset_basic.bin", "rb");
    if (!f) {
        printf("cannot open dataset_basic.bin\n");
        exit(1);
    }
    vector_len = fread(area, 1, sizeof area, f);
    fclose(f);
}

static void reseal_header(void)
{
    put_u32(area + 28, crc32(area, 28));
}

/* After a deliberate mutation: fix both CRCs so the intended check is reached. */
static void reseal(void)
{
    put_u32(area + 16, crc32(area + DS_HEADER_SIZE, get_u32(area + 8) - DS_HEADER_SIZE));
    reseal_header();
}

static ds_error_t open_err(ds_status_t want_status)
{
    dataset_t ds;
    ds_error_t err = DS_OK;
    CHECK_INT(want_status, dataset_open(&ds, area, sizeof area, &err));
    return err;
}

/* Catches: C and Python disagreeing on any field of format v1. */
static void basic_vector_is_valid(void)
{
    dataset_t ds;
    ds_error_t err = DS_ERR_MAGIC;
    const uint8_t *data;
    uint32_t len;
    ds_alarm_t a;

    load_vector();
    CHECK_INT(868, vector_len);
    CHECK_INT(DS_VALID, dataset_open(&ds, area, sizeof area, &err));
    CHECK_INT(DS_OK, err);
    CHECK_INT(868, ds.total_size);
    CHECK_INT(2, ds.clip_count);
    CHECK_INT(3, ds.alarm_count);
    CHECK_INT((long)get_u32(area + 16), (long)ds.body_crc32);

    CHECK_INT(1, dataset_clip(&ds, 1, &data, &len));
    CHECK_INT(612, data - area);
    CHECK_INT(256, len);
    CHECK_INT(0, dataset_clip(&ds, 2, &data, &len));

    CHECK_INT(1, dataset_alarm(&ds, 1, &a));
    CHECK_INT(1, a.enabled);
    CHECK_INT(3, a.repeat);
    CHECK_INT(0x60, a.days);
    CHECK_INT(20, a.hour);
    CHECK_INT(30, a.minute);
    CHECK_INT(1, a.clip_id);
    CHECK_INT(1, dataset_alarm(&ds, 2, &a));
    CHECK_INT(0, a.enabled);
    CHECK_INT(2026, a.year);
    CHECK_INT(12, a.month);
    CHECK_INT(24, a.day);
    CHECK_INT(0, dataset_alarm(&ds, 3, &a));
}

/* Catches: an erased area reported as corrupt (the board would show ERROR detail wrongly). */
static void blank_area_is_empty(void)
{
    memset(area, 0xFF, sizeof area);
    CHECK_INT(DS_OK, open_err(DS_EMPTY));
}

/* Catches: a header interrupted while being written (header_crc32 still 0xFF) taken as valid. */
static void partial_header_is_corrupt(void)
{
    load_vector();
    memset(area + 28, 0xFF, 4);
    CHECK_INT(DS_ERR_HEADER_CRC, open_err(DS_CORRUPT));
}

/* Catches: rejecting the smallest legal dataset (no clips, no alarms). */
static void zero_clip_dataset_is_valid(void)
{
    dataset_t ds;

    memset(area, 0xFF, sizeof area);
    memcpy(area, "VRDS\x01\x00\x20\x00", 8);
    put_u32(area + 8, DS_HEADER_SIZE);
    memset(area + 12, 0, 16);
    put_u32(area + 16, crc32(area, 0));
    reseal_header();
    CHECK_INT(DS_VALID, dataset_open(&ds, area, sizeof area, NULL));
    CHECK_INT(0, ds.clip_count);
}

/* Catches: audio damage going unnoticed. */
static void body_bit_flip_is_corrupt(void)
{
    load_vector();
    area[200] ^= 0x01;
    CHECK_INT(DS_ERR_BODY_CRC, open_err(DS_CORRUPT));
}

/* Catches: a clip pointing into the header, directory or alarm records. */
static void clip_in_metadata_area_is_rejected(void)
{
    load_vector();
    put_u32(area + CLIP0_ENTRY + 4, 32);
    reseal();
    CHECK_INT(DS_ERR_CLIP_RANGE, open_err(DS_CORRUPT));
}

static void overlapping_clips_are_rejected(void)
{
    load_vector();
    put_u32(area + CLIP1_ENTRY + 4, 100);
    reseal();
    CHECK_INT(DS_ERR_CLIP_RANGE, open_err(DS_CORRUPT));
}

static void clip_past_total_size_is_rejected(void)
{
    load_vector();
    put_u32(area + CLIP1_ENTRY + 8, 512);
    reseal();
    CHECK_INT(DS_ERR_CLIP_RANGE, open_err(DS_CORRUPT));
}

/* Catches: clip format the decoder cannot play (length not whole blocks). */
static void clip_length_not_whole_blocks_is_rejected(void)
{
    load_vector();
    put_u32(area + CLIP1_ENTRY + 8, 255);
    reseal();
    CHECK_INT(DS_ERR_CLIP, open_err(DS_CORRUPT));
}

static void bad_alarm_field_is_rejected(void)
{
    load_vector();
    area[ALARM0 + 8] = 24;          /* hour */
    reseal();
    CHECK_INT(DS_ERR_ALARM, open_err(DS_CORRUPT));
}

static void alarm_clip_out_of_range_is_rejected(void)
{
    load_vector();
    area[ALARM0 + 10] = 2;          /* clip_id, only clips 0 and 1 exist */
    reseal();
    CHECK_INT(DS_ERR_ALARM, open_err(DS_CORRUPT));
}

/* Catches: "selected days" with no day selected (Python rejects it too). */
static void selected_days_without_days_is_rejected(void)
{
    load_vector();
    area[ALARM0 + 12 + 3] = 0;      /* alarm 1: repeat 3, days 0 */
    reseal();
    CHECK_INT(DS_ERR_ALARM, open_err(DS_CORRUPT));
}

#define ALARM2 (ALARM0 + 2 * DS_ALARM_SIZE)   /* the "once" alarm, 2026-12-24 */

static void set_once_date(uint16_t year, uint8_t month, uint8_t day)
{
    area[ALARM2 + 4] = (uint8_t)year;
    area[ALARM2 + 5] = (uint8_t)(year >> 8);
    area[ALARM2 + 6] = month;
    area[ALARM2 + 7] = day;
}

/* Catches: a date that does not exist reaching the M3 scheduler. */
static void impossible_once_date_is_rejected(void)
{
    load_vector();
    set_once_date(2026, 2, 30);
    reseal();
    CHECK_INT(DS_ERR_ALARM, open_err(DS_CORRUPT));

    load_vector();
    set_once_date(2026, 2, 29);     /* 2026 is not a leap year */
    reseal();
    CHECK_INT(DS_ERR_ALARM, open_err(DS_CORRUPT));

    load_vector();
    set_once_date(2026, 4, 31);
    reseal();
    CHECK_INT(DS_ERR_ALARM, open_err(DS_CORRUPT));
}

/* Catches: leap-year rule too strict (Feb 29 in a leap year is a real date). */
static void leap_day_is_accepted(void)
{
    load_vector();
    set_once_date(2028, 2, 29);
    reseal();
    CHECK_INT(DS_OK, open_err(DS_VALID));
}

/* Catches: total_size beyond sectors 6–7, which would make the CRC read past the area. */
static void oversize_total_is_rejected(void)
{
    load_vector();
    put_u32(area + 8, DS_MAX_SIZE + 4);
    reseal_header();
    CHECK_INT(DS_ERR_TOTAL_SIZE, open_err(DS_CORRUPT));
}

/* Catches: accessors handing out data from a dataset that failed validation. */
static void corrupt_dataset_has_no_clips(void)
{
    dataset_t ds;
    const uint8_t *data;
    uint32_t len;

    load_vector();
    area[200] ^= 0x01;
    dataset_open(&ds, area, sizeof area, NULL);
    CHECK_INT(0, ds.clip_count);
    CHECK_INT(0, dataset_clip(&ds, 0, &data, &len));
}

int main(void)
{
    basic_vector_is_valid();
    blank_area_is_empty();
    partial_header_is_corrupt();
    zero_clip_dataset_is_valid();
    body_bit_flip_is_corrupt();
    clip_in_metadata_area_is_rejected();
    overlapping_clips_are_rejected();
    clip_past_total_size_is_rejected();
    clip_length_not_whole_blocks_is_rejected();
    bad_alarm_field_is_rejected();
    alarm_clip_out_of_range_is_rejected();
    selected_days_without_days_is_rejected();
    impossible_once_date_is_rejected();
    leap_day_is_accepted();
    oversize_total_is_rejected();
    corrupt_dataset_has_no_clips();

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all dataset tests passed\n");
    return 0;
}
