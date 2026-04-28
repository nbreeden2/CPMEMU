#ifndef CPMEMU_DISASM_H
#define CPMEMU_DISASM_H

#include <stdint.h>
#include <stddef.h>

/* Disassemble one Z80 instruction starting at addr. Writes the mnemonic
 * (e.g. "LD A,(HL)", "JP NZ,1234") to buf and returns the instruction's
 * length in bytes (1..4). Reads memory via mem_read, so PHANTOM and
 * other bus effects are honored. Recognizes the documented Z80 set plus
 * the common undocumented opcodes implemented by cpu.c: SLL, IXH/IXL,
 * IYH/IYL, and the DDCB/FDCB result-register forms. */
int disasm_one(uint16_t addr, char *buf, size_t bufsz);

/* Disassemble one Intel 8080 instruction at addr. The mnemonic style
 * is the period-correct Intel set (MOV / MVI / LXI / DAD / INX / INR /
 * JMP / JNZ / ADI / SUI etc.) rather than the Zilog set. Only handles
 * the documented 8080 opcode space; bytes 08, 10, 18, 20, 28, 30, 38,
 * CB, D9, DD, ED, FD are emitted as "DB nn" since on a real 8080 they
 * were undocumented (and on cpmemu in 8080-TRAP mode they would never
 * execute). Returns 1..3. */
int disasm_one_8080(uint16_t addr, char *buf, size_t bufsz);

/* Personality-aware dispatcher. Returns disasm_one() for Z80,
 * disasm_one_8080() for 8080. The monitor uses this everywhere so a
 * single M-command toggle changes all disassembly output. */
int disasm_one_personality(uint16_t addr, char *buf, size_t bufsz);

#endif
