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

#endif
