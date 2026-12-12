#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <unicorn/unicorn.h>
#include <unicorn/arm64.h>

int main() {
    uc_engine *engine = nullptr;
    assert(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &engine) == UC_ERR_OK);
    assert(uc_mem_map(engine, 0x10000000, 0x1000, UC_PROT_ALL) == UC_ERR_OK);

    // mov x0, #42; ret
    constexpr std::array<uint8_t, 8> code{0x40, 0x05, 0x80, 0xd2, 0xc0, 0x03, 0x5f, 0xd6};
    assert(uc_mem_write(engine, 0x10000000, code.data(), code.size()) == UC_ERR_OK);
    uint64_t stack = 0x20000000;
    assert(uc_mem_map(engine, stack, 0x1000, UC_PROT_ALL) == UC_ERR_OK);
    uint64_t stack_pointer = stack + 0xff0;
    assert(uc_reg_write(engine, UC_ARM64_REG_SP, &stack_pointer) == UC_ERR_OK);
    assert(uc_emu_start(engine, 0x10000000, 0, 100000, 16) == UC_ERR_OK);
    uint64_t result = 0;
    assert(uc_reg_read(engine, UC_ARM64_REG_X0, &result) == UC_ERR_OK);
    assert(result == 42);

    const char payload[] = "EMU12345";
    assert(uc_mem_write(engine, 0x10000100, payload, sizeof(payload)) == UC_ERR_OK);
    char round_trip[sizeof(payload)]{};
    assert(uc_mem_read(engine, 0x10000100, round_trip, sizeof(round_trip)) == UC_ERR_OK);
    assert(std::memcmp(payload, round_trip, sizeof(payload)) == 0);

    assert(uc_close(engine) == UC_ERR_OK);
    std::cout << "ARM64 execution, register, and memory smoke test passed\n";
}
