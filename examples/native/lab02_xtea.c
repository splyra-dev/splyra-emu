#include "lab_types.h"

static const u32 XTEA_DELTA = 0x9e3779b9u;

LAB_EXPORT i32 xtea_encrypt(u32 *v, const u32 *key, u32 rounds) {
    if (!v || !key || rounds == 0) {
        return -1;
    }
    u32 v0 = v[0];
    u32 v1 = v[1];
    u32 sum = 0;
    for (u32 i = 0; i < rounds; ++i) {
        v0 += (((v1 << 4) ^ (v1 >> 5)) + v1) ^ (sum + key[sum & 3u]);
        sum += XTEA_DELTA;
        v1 += (((v0 << 4) ^ (v0 >> 5)) + v0) ^ (sum + key[(sum >> 11) & 3u]);
    }
    v[0] = v0;
    v[1] = v1;
    return 0;
}

LAB_EXPORT i32 xtea_decrypt(u32 *v, const u32 *key, u32 rounds) {
    if (!v || !key || rounds == 0) {
        return -1;
    }
    u32 v0 = v[0];
    u32 v1 = v[1];
    u32 sum = XTEA_DELTA * rounds;
    for (u32 i = 0; i < rounds; ++i) {
        v1 -= (((v0 << 4) ^ (v0 >> 5)) + v0) ^ (sum + key[(sum >> 11) & 3u]);
        sum -= XTEA_DELTA;
        v0 -= (((v1 << 4) ^ (v1 >> 5)) + v1) ^ (sum + key[sum & 3u]);
    }
    v[0] = v0;
    v[1] = v1;
    return 0;
}

LAB_EXPORT u32 checksum32(const u8 *data, u32 len) {
    if (!data) {
        return 0;
    }
    u32 hash = 0x811c9dc5u;
    for (u32 i = 0; i < len; ++i) {
        hash ^= (u32)data[i];
        hash *= 0x01000193u;
    }
    return hash;
}
