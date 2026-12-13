.text
.global fixture_entry
.type fixture_entry,%function
fixture_entry:
    mov x0, #10
    bl emu_add
    mov x0, #7
    bl emu_mul
    ret
.size fixture_entry, .-fixture_entry

.global fixture_callback_entry
.type fixture_callback_entry,%function
fixture_callback_entry:
    mov x0, #40
    mov x1, #2
    bl emu_add
    ret
.size fixture_callback_entry, .-fixture_callback_entry

.global fixture_fixed_entry
.type fixture_fixed_entry,%function
fixture_fixed_entry:
    mov x0, #99
    bl emu_mul
    ret
.size fixture_fixed_entry, .-fixture_fixed_entry

.text
.global _start
.type _start,%function
_start:
    b fixture_entry
.size _start, .-_start
