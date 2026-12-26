#include "lab_types.h"

extern i32 env_is_rooted(void);
extern u8 env_mix_byte(u8 b, u32 idx);

/* "SPLYRA{EMU_LAB_06_PASS}" XORed with (0x5a + i). */
static const u8 ENC_FLAG[23] = {
    0x09, 0x0b, 0x10, 0x04, 0x0c, 0x1e, 0x1b, 0x24,
    0x2f, 0x36, 0x3b, 0x29, 0x27, 0x25, 0x37, 0x59,
    0x5c, 0x34, 0x3c, 0x2c, 0x3d, 0x3c, 0x0d
};

/*
 * Passing the local stack buffer address to a noinline helper forces Clang
 * (-fstack-protector-strong) to emit a real TPIDR_EL0+0x28 stack canary check
 * and reference __stack_chk_fail via PLT.
 */
__attribute__((noinline)) static void decode_into_scratch(u8 *scratch, u32 len) {
    for (u32 i = 0; i < len; ++i) {
        scratch[i] = env_mix_byte(ENC_FLAG[i], i);
    }
    scratch[len] = 0;
}

LAB_EXPORT i32 decode_flag(char *out, u32 cap) {
    u8 scratch[32];
    const u32 flag_len = (u32)sizeof(ENC_FLAG);

    if (!out || cap < flag_len + 1u) {
        return -2;
    }
    if (env_is_rooted() != 0) {
        return -1;
    }

    decode_into_scratch(scratch, flag_len);
    for (u32 i = 0; i <= flag_len; ++i) {
        out[i] = (char)scratch[i];
    }
    return 0;
}
