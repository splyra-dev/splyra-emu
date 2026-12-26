# Splyra Emu Roadmap / TODO

Planned enhancements after `v0.1.0`.

## Examples (`examples/` — Progressive Emu Labs)

Build a Frida-Labs–style series of self-contained C/ASM sources + one-command Android ARM64 build script + runnable Lua scripts for Host Sandbox teaching and regression testing:

- [ ] **01 · Shellcode Calculator** — Raw ARM64 mapping & execution (`Emu.new`, `map`, `write`, `setReg`, `run`/`call`, `reg`, `close`).
- [ ] **02 · Pure Algorithm `.so`** — Offline invocation of self-contained TEA/XTEA/RC4/Base64 (`loadElfFile`, `alloc`, `write`, `symbol`, `call`, `read`).
- [ ] **03 · Fixed Import Stub Bypass** — Pin external `check_license()` / `get_timestamp()` imports (`stubImport` with integer & 64-bit `Ptr`).
- [ ] **04 · Lua Callback Libc** — Handle `strlen` / `memcpy` / custom key fetch inside Lua callbacks with `emu:read`/`emu:write`.
- [ ] **05 · Re-entrant Brute-Force Loop** — Reuse one `EmuInstance` to batch-call a decryption routine with `timeoutMs`/`maxInsn` bounds.
- [ ] **06 · `DT_NEEDED` Troubleshooting & Flag CrackMe** — Inspect `uc:info()`, resolve missing imports step-by-step, recover flag, and clean up via `Splyra.reset()`.
- [ ] **07 · Stack-Protected / Anti-Debug `.so`** — Demonstrate `TPIDR_EL0` stack canary and (once `hookIntr` lands) inline `svc #0` handling.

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
