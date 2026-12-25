/* the cartridge a title's player carries (REF_EMBEDDED, main.c): ref_cartridge to ref_cartridge_end */
#ifdef __APPLE__
#define SYM(x) _##x
    .section __TEXT,__const
#elif defined(_WIN32)
#define SYM(x) x
    .section .rdata,"dr"
#else
#define SYM(x) x
    .section .rodata
#endif
    .globl SYM(ref_cartridge)
    .globl SYM(ref_cartridge_end)
    .balign 16
SYM(ref_cartridge):
    .incbin REF_CARTRIDGE
SYM(ref_cartridge_end):
    .byte 0
#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
