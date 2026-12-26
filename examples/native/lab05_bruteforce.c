#include "lab_types.h"

/* Hash computed for pin = 739, salt = 0x2026 (unique match in 0..999). */
static const u32 TARGET_HASH = 0x964e4966u;

/* "SPLYRA{LAB05_PIN_739!}" XORed with (((739 * 31 + 0x2026 + i * 17) ^ (739 >> 2)) & 0xff). */
static const u8 ENC_FLAG[22] = {
    0x48, 0x5c, 0x31, 0x37, 0x0d, 0x01, 0xca, 0xee,
    0xd2, 0xc6, 0xc5, 0xd3, 0x88, 0x68, 0x60, 0x54,
    0x54, 0x4b, 0x5e, 0x67, 0x6e, 0xcd
};

LAB_EXPORT i32 verify_pin(u32 pin, u32 salt) {
    u32 h = (pin * 2654435761u) ^ (salt * 0x45d9f3bu);
    h ^= (h >> 16);
    h *= 0x7feb352du;
    h ^= (h >> 15);
    return h == TARGET_HASH ? 1 : 0;
}

LAB_EXPORT i32 derive_flag(u32 pin, u32 salt, char *out, u32 cap) {
    const u32 flag_len = (u32)sizeof(ENC_FLAG);
    if (!out || cap < flag_len + 1u) {
        return -2;
    }
    if (verify_pin(pin, salt) == 0) {
        return -1;
    }
    for (u32 i = 0; i < flag_len; ++i) {
        const u8 k = (u8)(((pin * 31u + salt + i * 17u) ^ (pin >> 2)) & 0xffu);
        out[i] = (char)(ENC_FLAG[i] ^ k);
    }
    out[flag_len] = '\0';
    return 0;
}
