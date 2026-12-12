.text
.global fixture_entry
.type fixture_entry,%function
fixture_entry:
    mov x0, #42
    ret
.size fixture_entry, .-fixture_entry

.section .data
.global emu_import_pointer
emu_import_pointer:
    .xword emu_import

.text
.global _start
.type _start,%function
_start:
    mov x0, #42
    ret
.size _start, .-_start
