/* The game's instruction arrays, embedded from data\sticktime-code.bin (built by
 * tools\build_game.py). A .S file rather than board_build.embed_files because the
 * loader needs the blob 4-byte aligned: Lua's VM reads Instruction words, and an
 * unaligned code pointer would fault.
 * tools\build_game.py rewrites the size line below, which forces this file to rebuild. */
/* code blob: 104612 bytes */
    .section .rodata.sticktime_code, "a"
    .balign 4
    .global sticktime_code_start
sticktime_code_start:
    .incbin "data/sticktime-code.bin"
    .global sticktime_code_end
sticktime_code_end:
    .balign 4
