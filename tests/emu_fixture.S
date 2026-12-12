.text
.global _start
.type _start,%function
_start:
    mov x0, #42
    ret
.size _start, .-_start
