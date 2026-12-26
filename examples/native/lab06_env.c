#include "lab_types.h"

/*
 * Link-time dummy library used solely so liblab06_crackme.so records a real
 * DT_NEEDED: liblab06_env.so entry. At emulation time, both imports are
 * intercepted via uc:stubImport().
 */
LAB_EXPORT i32 env_is_rooted(void) {
    return 1;
}

LAB_EXPORT u8 env_mix_byte(u8 b, u32 idx) {
    return (u8)(b ^ (u8)idx);
}
