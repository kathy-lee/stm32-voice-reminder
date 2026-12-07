#include "frame.h"

#include "check.h"

#include <string.h>

static frame_parser_t parser;
static uint32_t now;

/* Pushes `n` bytes 1 ms apart; returns the number of frames found, keeps the last in *last. */
static int push_all(const uint8_t *bytes, size_t n, frame_t *last)
{
    int found = 0;
    frame_t f;

    for (size_t i = 0; i < n; i++) {
        if (frame_parser_push(&parser, bytes[i], now++, &f)) {
            found++;
            if (last)
                *last = f;
        }
    }
    return found;
}

static size_t make(uint8_t *out, uint8_t cmd, uint8_t seq, const char *payload)
{
    return frame_build(out, FRAME_MAX, cmd, seq, (const uint8_t *)payload,
                       (uint16_t)strlen(payload));
}

static void reset(void)
{
    frame_parser_init(&parser);
    now = 1000;
}

/* Catches: field order or byte order differing from the spec. */
static void build_layout_matches_spec(void)
{
    uint8_t f[FRAME_MAX];
    size_t n = make(f, 0x11, 7, "abc");

    CHECK_INT(10, n);
    CHECK_INT(0xA5, f[0]);
    CHECK_INT(0x11, f[1]);
    CHECK_INT(7, f[2]);
    CHECK_INT(3, f[3]);
    CHECK_INT(0, f[4]);
    CHECK_INT('a', f[5]);
}

static void round_trip_single_frame(void)
{
    uint8_t f[FRAME_MAX];
    frame_t got = {0};

    reset();
    size_t n = make(f, 0x11, 7, "abc");
    CHECK_INT(1, push_all(f, n, &got));
    CHECK_INT(0x11, got.cmd);
    CHECK_INT(7, got.seq);
    CHECK_INT(3, got.len);
    CHECK_INT(0, memcmp(got.payload, "abc", 3));
}

/* Catches: a frame lost because the previous one's bytes were not cleared. */
static void two_frames_back_to_back(void)
{
    uint8_t f[2 * FRAME_MAX];

    reset();
    size_t n = make(f, 0x01, 1, "");
    n += make(f + n, 0x02, 2, "xy");
    CHECK_INT(2, push_all(f, n, NULL));
}

/* Catches: boot text or other non-frame bytes confusing the parser. */
static void garbage_before_frame_is_skipped(void)
{
    uint8_t f[FRAME_MAX];
    const char *text = "ready: press USER to play\r\n";

    reset();
    size_t n = make(f, 0x02, 9, "");
    CHECK_INT(0, push_all((const uint8_t *)text, strlen(text), NULL));
    CHECK_INT(1, push_all(f, n, NULL));
}

/* Catches: a corrupted frame being acted on, or blocking the next one. */
static void bad_crc_is_dropped_silently(void)
{
    uint8_t f[FRAME_MAX];

    reset();
    size_t n = make(f, 0x11, 3, "data");
    f[n - 1] ^= 0xFF;
    CHECK_INT(0, push_all(f, n, NULL));
    n = make(f, 0x11, 4, "data");
    CHECK_INT(1, push_all(f, n, NULL));
}

/* Catches: a huge false length making the parser wait for bytes that never come. */
static void oversize_length_is_rejected(void)
{
    uint8_t bad[] = {0xA5, 0x01, 0x00, 0xFF, 0xFF};
    uint8_t f[FRAME_MAX];

    reset();
    CHECK_INT(0, push_all(bad, sizeof bad, NULL));
    CHECK_INT(0, parser.fill);
    size_t n = make(f, 0x01, 5, "");
    CHECK_INT(1, push_all(f, n, NULL));
}

/* Catches: half a frame from before a pause being joined to later bytes. */
static void gap_timeout_discards_partial(void)
{
    uint8_t f[FRAME_MAX];
    frame_t out;

    reset();
    size_t n = make(f, 0x11, 1, "abc");
    push_all(f, 4, NULL);
    CHECK_INT(4, parser.fill);
    now += FRAME_GAP_MS + 50;
    frame_parser_push(&parser, 0x00, now++, &out);
    CHECK_INT(0, parser.fill);
    CHECK_INT(1, push_all(f, n, NULL));
}

/* Catches: skipping a rejected candidate's whole claimed length, which would
 * swallow the start of the real frame that follows a false 0xA5. */
static void false_sof_inside_rejected_frame(void)
{
    uint8_t bytes[64] = {0xA5, 0x01, 0x00, 0x08, 0x00};   /* false header claiming 8 bytes */
    frame_t got = {0};

    reset();
    size_t n = 5 + make(bytes + 5, 0x02, 3, "ab");        /* real frame starts at byte 5 */
    bytes[n++] = 0x00;                                     /* fills the false candidate to 15 bytes */
    CHECK_INT(1, push_all(bytes, n, &got));
    CHECK_INT(0x02, got.cmd);
    CHECK_INT(3, got.seq);
}

/* Catches: treating 0xA5 inside a payload as a new frame start. */
static void payload_containing_a5_is_fine(void)
{
    uint8_t f[FRAME_MAX];
    frame_t got = {0};

    reset();
    size_t n = make(f, 0x11, 0xA5, "\xA5\xA5\xA5");
    CHECK_INT(1, push_all(f, n, &got));
    CHECK_INT(3, got.len);
    CHECK_INT(0, memcmp(got.payload, "\xA5\xA5\xA5", 3));
}

/* Catches: the largest legal frame being refused. */
static void max_payload_round_trip(void)
{
    static uint8_t payload[FRAME_MAX_PAYLOAD], f[FRAME_MAX];
    frame_t got = {0};

    reset();
    memset(payload, 0x5A, sizeof payload);
    size_t n = frame_build(f, sizeof f, 0x11, 1, payload, FRAME_MAX_PAYLOAD);
    CHECK_INT(FRAME_MAX, n);
    CHECK_INT(1, push_all(f, n, &got));
    CHECK_INT(FRAME_MAX_PAYLOAD, got.len);
}

static void build_rejects_small_buffer(void)
{
    uint8_t f[8];

    CHECK_INT(0, frame_build(f, 6, 0x01, 0, NULL, 0));
    CHECK_INT(7, frame_build(f, 7, 0x01, 0, NULL, 0));
    CHECK_INT(0, frame_build(f, sizeof f, 0x01, 0, f, FRAME_MAX_PAYLOAD + 1));
}

int main(void)
{
    build_layout_matches_spec();
    round_trip_single_frame();
    two_frames_back_to_back();
    garbage_before_frame_is_skipped();
    bad_crc_is_dropped_silently();
    oversize_length_is_rejected();
    gap_timeout_discards_partial();
    false_sof_inside_rejected_frame();
    payload_containing_a5_is_fine();
    max_payload_round_trip();
    build_rejects_small_buffer();

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all frame tests passed\n");
    return 0;
}
