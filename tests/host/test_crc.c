#include "crc.h"

#include "check.h"

/* Catches: wrong polynomial, missing reflection or missing final XOR.
 * 0xCBF43926 is the standard CRC-32 check value (= Python zlib.crc32). */
static void crc32_known_answer(void)
{
    CHECK_INT(0xCBF43926L, (long)crc32("123456789", 9));
}

/* Catches: wrong init/xorout pairing (init ^ xorout must cancel). */
static void crc32_of_nothing_is_zero(void)
{
    CHECK_INT(0, (long)crc32("", 0));
}

/* Catches: reflected or wrongly initialised CRC-16.
 * 0x29B1 is the CRC-16/CCITT-FALSE check value. */
static void crc16_known_answer(void)
{
    CHECK_INT(0x29B1, crc16_ccitt("123456789", 9));
}

/* Catches: an output XOR, which CCITT-FALSE does not have. */
static void crc16_of_nothing_is_init(void)
{
    CHECK_INT(0xFFFF, crc16_ccitt("", 0));
}

int main(void)
{
    crc32_known_answer();
    crc32_of_nothing_is_zero();
    crc16_known_answer();
    crc16_of_nothing_is_init();

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all CRC tests passed\n");
    return 0;
}
