#include <array>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <elf.h>
#include <unicorn/unicorn.h>
#include <unicorn/arm64.h>

uc_engine *g_engine = nullptr;
void stop_before_ret(uc_engine *engine, uint64_t address, uint32_t, void *) {
    uint32_t instruction = 0;
    if (uc_mem_read(engine, address, &instruction, sizeof(instruction)) == UC_ERR_OK && instruction == 0xd65f03c0u)
        uc_emu_stop(engine);
}

int main() {
    uc_engine *engine = nullptr;
    assert(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &engine) == UC_ERR_OK);
    g_engine = engine;
    assert(uc_mem_map(engine, 0x10000000, 0x1000, UC_PROT_ALL) == UC_ERR_OK);

    // mov x0, #42; ret
    constexpr std::array<uint8_t, 8> code{0x40, 0x05, 0x80, 0xd2, 0xc0, 0x03, 0x5f, 0xd6};
    assert(uc_mem_write(engine, 0x10000000, code.data(), code.size()) == UC_ERR_OK);
    uint64_t stack = 0x20000000;
    assert(uc_mem_map(engine, stack, 0x1000, UC_PROT_ALL) == UC_ERR_OK);
    uint64_t stack_pointer = stack + 0xff0;
    assert(uc_reg_write(engine, UC_ARM64_REG_SP, &stack_pointer) == UC_ERR_OK);
    uc_hook return_hook{};
    assert(uc_hook_add(engine, &return_hook, UC_HOOK_CODE, reinterpret_cast<void *>(stop_before_ret), nullptr,
                       0x10000000, 0x10000007) == UC_ERR_OK);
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

    const std::string fixture = SPLYRA_EMU_FIXTURE_PATH;
    std::vector<uint8_t> elf;
    {
        std::ifstream input(fixture, std::ios::binary);
        assert(input.good());
        elf.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    assert(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &engine) == UC_ERR_OK);
    uint64_t base = 0x40000000;
    Elf64_Ehdr header{};
    std::memcpy(&header, elf.data(), sizeof(header));
    std::vector<Elf64_Phdr> phdrs(header.e_phnum);
    std::memcpy(phdrs.data(), elf.data() + header.e_phoff, phdrs.size() * sizeof(Elf64_Phdr));
    uint64_t min_vaddr = UINT64_MAX;
    uint64_t max_vaddr = 0;
    for (const auto &phdr : phdrs) {
        if (phdr.p_type != PT_LOAD) continue;
        min_vaddr = std::min(min_vaddr, static_cast<uint64_t>(phdr.p_vaddr) & ~uint64_t(0xfff));
        max_vaddr = std::max(max_vaddr, (static_cast<uint64_t>(phdr.p_vaddr + phdr.p_memsz) + 0xfff) & ~uint64_t(0xfff));
    }
    assert(uc_mem_map(engine, base, max_vaddr - min_vaddr, UC_PROT_ALL) == UC_ERR_OK);
    for (const auto &phdr : phdrs) {
        if (phdr.p_type != PT_LOAD || phdr.p_filesz == 0) continue;
        assert(uc_mem_write(engine, base + phdr.p_vaddr - min_vaddr, elf.data() + phdr.p_offset, phdr.p_filesz) == UC_ERR_OK);
    }
    uint64_t entry = base + header.e_entry - min_vaddr;
    // The generated ELF must contain two real JUMP_SLOT imports.
    const auto dynamic = std::find_if(phdrs.begin(), phdrs.end(), [](const Elf64_Phdr &phdr) { return phdr.p_type == PT_DYNAMIC; });
    assert(dynamic != phdrs.end());
    uint64_t rela_address = 0;
    uint64_t rela_size = 0;
    uint64_t strtab_vaddr = 0;
    uint64_t strtab_size = 0;
    auto *dynamic_entries = reinterpret_cast<const Elf64_Dyn *>(elf.data() + dynamic->p_offset);
    for (size_t i = 0; i < dynamic->p_filesz / sizeof(Elf64_Dyn) && dynamic_entries[i].d_tag != DT_NULL; ++i) {
        if (dynamic_entries[i].d_tag == DT_JMPREL) rela_address = dynamic_entries[i].d_un.d_ptr;
        if (dynamic_entries[i].d_tag == DT_PLTRELSZ) rela_size = dynamic_entries[i].d_un.d_val;
        if (dynamic_entries[i].d_tag == DT_STRTAB) strtab_vaddr = dynamic_entries[i].d_un.d_ptr;
        if (dynamic_entries[i].d_tag == DT_STRSZ) strtab_size = dynamic_entries[i].d_un.d_val;
    }
    assert(rela_size >= sizeof(Elf64_Rela) * 2);
    bool has_add = false, has_mul = false;
    for (size_t index = 0; index < rela_size / sizeof(Elf64_Rela); ++index) {
        Elf64_Rela relocation{};
        std::memcpy(&relocation, elf.data() + rela_address + index * sizeof(Elf64_Rela), sizeof(relocation));
        const uint32_t type = ELF64_R_TYPE(relocation.r_info);
        assert(type == R_AARCH64_JUMP_SLOT);
        Elf64_Sym symbol{};
        const uint64_t symbol_table = [&]() {
            for (size_t i = 0; i < dynamic->p_filesz / sizeof(Elf64_Dyn) && dynamic_entries[i].d_tag != DT_NULL; ++i)
                if (dynamic_entries[i].d_tag == DT_SYMTAB) return dynamic_entries[i].d_un.d_ptr;
            return uint64_t(0);
        }();
        std::memcpy(&symbol, elf.data() + symbol_table + ELF64_R_SYM(relocation.r_info) * sizeof(symbol), sizeof(symbol));
        assert(symbol.st_name < strtab_size);
        const char *name = reinterpret_cast<const char *>(elf.data() + strtab_vaddr + symbol.st_name);
        assert(static_cast<size_t>(name - reinterpret_cast<const char *>(elf.data())) < elf.size());
        if (std::string(name) == "emu_add") has_add = true;
        if (std::string(name) == "emu_mul") has_mul = true;
    }
    assert(has_add && has_mul);

    assert(uc_close(engine) == UC_ERR_OK);

    std::cout << "ARM64 execution, register, and memory smoke test passed\n";
}
