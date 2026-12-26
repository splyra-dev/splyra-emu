#include "lab_types.h"

extern i32 check_license(void);
extern u64 get_server_token(void);

/* "SPLYRA{LAB03_STUB_WIN}" XORed with little-endian bytes of 0x53504c5952413033. */
static const u8 ENC_FLAG[22] = {
    0x60, 0x60, 0x0d, 0x0b, 0x0b, 0x0d, 0x2b, 0x1f,
    0x72, 0x72, 0x71, 0x61, 0x06, 0x1f, 0x04, 0x06,
    0x71, 0x6f, 0x16, 0x1b, 0x17, 0x31
};

LAB_EXPORT i32 get_vip_flag(char *out, u32 cap) {
    const u32 flag_len = (u32)sizeof(ENC_FLAG);
    if (!out || cap < flag_len + 1u) {
        return -2;
    }
    if (check_license() == 0) {
        return -1;
    }
    const u64 tok = get_server_token();
    for (u32 i = 0; i < flag_len; ++i) {
        const u8 k = (u8)((tok >> ((i % 8u) * 8u)) & 0xffu);
        out[i] = (char)(ENC_FLAG[i] ^ k);
    }
    out[flag_len] = '\0';
    return 0;
}
