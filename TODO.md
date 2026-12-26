# Splyra Emu Roadmap / TODO

Planned enhancements after `v0.1.0`.

## Examples (`examples/` — Progressive Emu Labs)

Build a Frida-Labs–style series of self-contained C/ASM sources + one-command Android ARM64 build script + runnable Lua scripts for Host Sandbox teaching and regression testing:

- [x] **01 · Shellcode Calculator** — Raw ARM64 XOR-decode loop (`Emu.new`, `map`, `alloc`, `write`, `read`, `setReg`, `reg`, `run`, `call`, `close`) → `SPLYRA{LAB01_SHELLCODE}`.
- [x] **02 · Pure Algorithm `.so`** — Offline XTEA decryption via `Bundle.read` + `loadElf` / `loadElfFile` + `symbol` → `SPLYRA{LAB02_XTEA_SO!!}`.
- [x] **03 · Fixed Import Stub Bypass** — Pin `check_license()` / 64-bit `get_server_token()` via `stubImport` → `SPLYRA{LAB03_STUB_WIN}`.
- [x] **04 · Lua Callback Libc** — Handle `my_strlen` / `my_memcpy` / `fetch_secret_key` in Lua callbacks → `SPLYRA{LAB04_LUA_CB!!}`.
- [x] **05 · Re-entrant Brute-Force Loop** — Reuse one `EmuInstance` with cached `symbol` & `{ timeoutMs, maxInsn }` to recover PIN `739` → `SPLYRA{LAB05_PIN_739!}`.
- [x] **06 · `DT_NEEDED` & Stack-Protected Flag CrackMe** — Inspect `uc:info()` for `liblab06_env.so`, run `-fstack-protector-strong` (`TPIDR_EL0+0x28` + `__stack_chk_fail` stub) → `SPLYRA{EMU_LAB_06_PASS}`.
- [ ] **07 · Inline `svc #0` / Anti-Debug `.so`** — Demonstrate inline `svc #0` interception once `hookIntr` lands.

## Register & Diagnostics UX

- [ ] Named register access: `uc:reg("x0")`, `uc:reg("sp")`, `uc:reg("pc")`, `uc:reg("lr")`, `uc:reg("nzcv")` (plus `uc:setReg(...)`).
- [ ] `uc:regs()` snapshot table returning common ARM64 registers for fast debugging.
- [ ] Richer unmapped-memory fault errors reporting faulting `PC`, accessed address, and read/write/fetch type.

## Unicorn Hooks

- [ ] `uc:hookCode(fn, start?, stop?)` — instruction-level tracing and last-PC diagnostics.
- [ ] `uc:hookMemUnmapped(fn)` — custom interception or dynamic lazy mapping on unmapped reads/writes/fetches.
- [ ] `uc:hookIntr(fn)` — intercept `svc #0` / software interrupts for inline syscall emulation.

## Built-in Libc Stub Presets

- [ ] Convenience preset `uc:stubLibc()` (or pure Lua helper module) covering `malloc`, `calloc`, `free` (backed by `uc:alloc`), `memcpy`, `memmove`, `memset`, `strlen`, `strcmp`, `strncmp`, and `__stack_chk_fail`.

## Advanced ELF & ABI (`v0.2+`)

- [ ] Execute `.init_array` constructors (C++ global init / string decryption).
- [ ] Optional multi-`.so` / `DT_NEEDED` recursive loading helper.
- [ ] Floating-point / NEON register access (`d0..d7` / `q0..q7`) and >8 stack arguments in `uc:call`.
- [ ] ARM32 (`armeabi-v7a`) guest emulation support.
