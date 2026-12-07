#include "dataset.h"
#include "crc.h"

#include <string.h>

#define FORMAT_VERSION 1u
#define AUDIO_FORMAT_IMA_ADPCM 1u
#define SAMPLE_RATE 8000u
#define BLOCK_BYTES 256u
#define REPEAT_ONCE 0u
#define REPEAT_DAYS 3u

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get_u32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static const uint8_t *dir_entry(const uint8_t *base, unsigned i)
{
    return base + DS_HEADER_SIZE + DS_DIR_ENTRY_SIZE * i;
}

static const uint8_t *alarm_record(const uint8_t *base, unsigned clips, unsigned i)
{
    return base + DS_HEADER_SIZE + DS_DIR_ENTRY_SIZE * clips + DS_ALARM_SIZE * i;
}

static int header_is_blank(const uint8_t *area)
{
    for (unsigned i = 0; i < DS_HEADER_SIZE; i++)
        if (area[i] != 0xFF)
            return 0;
    return 1;
}

/* Clip directory: entry fields, then the payload rule (M2 design §6.5). */
static ds_error_t check_clips(const uint8_t *base, unsigned clips, uint32_t payload_start,
                              uint32_t total)
{
    uint32_t end = (payload_start + 3u) & ~3u;

    for (unsigned i = 0; i < clips; i++) {
        const uint8_t *e = dir_entry(base, i);
        uint32_t offset = get_u32(e + 4), length = get_u32(e + 8);

        if (e[0] != i || e[1] != AUDIO_FORMAT_IMA_ADPCM || get_u16(e + 2) != SAMPLE_RATE ||
            offset % 4u != 0 || length == 0 || length % BLOCK_BYTES != 0)
            return DS_ERR_CLIP;
        /* In address order, after the metadata and the previous clip, inside total_size.
         * offset <= total keeps offset + length from overflowing. */
        if (offset < end || offset > total || length > total - offset)
            return DS_ERR_CLIP_RANGE;
        end = offset + length;
    }
    return DS_OK;
}

/* Days in `month` (1..12) of `year`, Gregorian leap rule. */
static unsigned days_in_month(unsigned year, unsigned month)
{
    static const uint8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = (year % 4u == 0 && year % 100u != 0) || year % 400u == 0;

    return days[month - 1] + (month == 2 && leap ? 1u : 0u);
}

static int alarm_is_valid(const uint8_t *r, unsigned i, unsigned clips)
{
    uint8_t flags = r[1], repeat = r[2], days = r[3], month = r[6], day = r[7];

    if (r[0] != i || (flags & ~1u) != 0 || repeat > REPEAT_DAYS || days > 0x7Fu)
        return 0;
    if (r[8] > 23 || r[9] > 59 || r[10] >= clips)
        return 0;
    if (repeat == REPEAT_DAYS && days == 0)
        return 0;
    if (repeat == REPEAT_ONCE &&
        (month < 1 || month > 12 || day < 1 || day > days_in_month(get_u16(r + 4), month)))
        return 0;
    return 1;
}

static ds_error_t check(const uint8_t *area, size_t area_size, dataset_t *ds)
{
    if (memcmp(area, "VRDS", 4) != 0)
        return DS_ERR_MAGIC;
    if (get_u16(area + 4) != FORMAT_VERSION)
        return DS_ERR_VERSION;
    if (get_u16(area + 6) != DS_HEADER_SIZE)
        return DS_ERR_HEADER_SIZE;
    if (get_u32(area + 28) != crc32(area, 28))
        return DS_ERR_HEADER_CRC;

    uint32_t total = get_u32(area + 8);
    unsigned clips = area[12], alarms = area[13];
    if (total < DS_HEADER_SIZE || total > DS_MAX_SIZE || total > area_size)
        return DS_ERR_TOTAL_SIZE;
    if (clips > DS_MAX_CLIPS || alarms > DS_MAX_ALARMS)
        return DS_ERR_COUNTS;

    uint32_t payload_start = DS_HEADER_SIZE + DS_DIR_ENTRY_SIZE * clips + DS_ALARM_SIZE * alarms;
    if (payload_start > total)
        return DS_ERR_TABLES;

    ds_error_t err = check_clips(area, clips, payload_start, total);
    if (err != DS_OK)
        return err;
    for (unsigned i = 0; i < alarms; i++)
        if (!alarm_is_valid(alarm_record(area, clips, i), i, clips))
            return DS_ERR_ALARM;

    /* Last, because it reads the whole body. */
    if (get_u32(area + 16) != crc32(area + DS_HEADER_SIZE, total - DS_HEADER_SIZE))
        return DS_ERR_BODY_CRC;

    ds->total_size = total;
    ds->body_crc32 = get_u32(area + 16);
    ds->clip_count = (uint8_t)clips;
    ds->alarm_count = (uint8_t)alarms;
    return DS_OK;
}

ds_status_t dataset_open(dataset_t *ds, const uint8_t *area, size_t area_size, ds_error_t *err)
{
    ds_error_t e = DS_OK;
    ds_status_t status;

    memset(ds, 0, sizeof *ds);
    ds->base = area;
    if (area_size < DS_HEADER_SIZE) {
        e = DS_ERR_TOTAL_SIZE;
        status = DS_CORRUPT;
    } else if (header_is_blank(area)) {
        status = DS_EMPTY;
    } else {
        e = check(area, area_size, ds);
        status = e == DS_OK ? DS_VALID : DS_CORRUPT;
    }
    if (err)
        *err = e;
    return status;
}

int dataset_clip(const dataset_t *ds, unsigned i, const uint8_t **data, uint32_t *len)
{
    if (i >= ds->clip_count)
        return 0;
    const uint8_t *e = dir_entry(ds->base, i);
    *data = ds->base + get_u32(e + 4);
    *len = get_u32(e + 8);
    return 1;
}

int dataset_alarm(const dataset_t *ds, unsigned i, ds_alarm_t *out)
{
    if (i >= ds->alarm_count)
        return 0;
    const uint8_t *r = alarm_record(ds->base, ds->clip_count, i);
    out->enabled = r[1] & 1u;
    out->repeat = r[2];
    out->days = r[3];
    out->year = get_u16(r + 4);
    out->month = r[6];
    out->day = r[7];
    out->hour = r[8];
    out->minute = r[9];
    out->clip_id = r[10];
    return 1;
}
