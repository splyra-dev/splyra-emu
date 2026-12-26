#include "lab_types.h"

extern u64 my_strlen(const char *s);
extern void *my_memcpy(void *dst, const void *src, u64 n);
extern u8 fetch_secret_key(const char *tag);

/* "SPLYRA{LAB04_LUA_CB!!}" XORed with (0x33 + len("splyra") + i). */
static const u8 ENC_FLAG[22] = {
    0x6a, 0x6a, 0x77, 0x65, 0x6f, 0x7f, 0x44, 0x0c,
    0x00, 0x00, 0x73, 0x70, 0x1a, 0x0a, 0x12, 0x09,
    0x16, 0x09, 0x09, 0x6d, 0x6c, 0x33
};

LAB_EXPORT i32 decrypt_flag(const char *tag, char *out, u32 cap) {
    const u32 flag_len = (u32)sizeof(ENC_FLAG);
    if (!tag || !out || cap < flag_len + 1u) {
        return -2;
    }
    const u64 tag_len = my_strlen(tag);
    my_memcpy(out, ENC_FLAG, flag_len);
    const u8 key = fetch_secret_key(tag);
    for (u32 i = 0; i < flag_len; ++i) {
        out[i] = (char)((u8)out[i] ^ (u8)(key + (u8)tag_len + (u8)i));
    }
    out[flag_len] = '\0';
    return 0;
}
