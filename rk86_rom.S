/* Embed mon32.bin (2 KB) twice to form a 4 KB page for i8080_m0_map_rom(). */
.section .rodata.rk86_rom_4k, "a"
.balign 4
.global rk86_rom_4k
rk86_rom_4k:
    .incbin "mon32.bin"
    .incbin "mon32.bin"
