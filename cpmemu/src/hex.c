#include "hex.h"
#include "memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int read_byte(const char *p) {
    int hi = hexval(p[0]);
    int lo = hexval(p[1]);
    if (hi < 0 || lo < 0) return -1;
    return (hi << 4) | lo;
}

static void note_byte(hex_result_t *r, uint16_t addr) {
    if (!r) return;
    if (!r->any_loaded) {
        r->first_addr = r->last_addr = addr;
        r->any_loaded = 1;
    } else {
        if (addr < r->first_addr) r->first_addr = addr;
        if (addr > r->last_addr)  r->last_addr  = addr;
    }
    r->bytes_loaded++;
}

int hex_load(const char *path, hex_mode_t mode,
             uint16_t *start_addr, hex_result_t *result) {
    if (result) memset(result, 0, sizeof *result);

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "hex_load: cannot open '%s'\n", path);
        return 1;
    }

    char line[600];
    int lineno = 0;
    uint32_t seg_base = 0;         /* for type-02 segment records */
    uint32_t linear_base = 0;      /* for type-04 linear records */

    while (fgets(line, sizeof line, f)) {
        lineno++;
        /* strip CR/LF/whitespace */
        size_t len = strlen(line);
        while (len && (line[len-1] == '\n' || line[len-1] == '\r' ||
                       line[len-1] == ' '  || line[len-1] == '\t')) {
            line[--len] = 0;
        }
        if (len == 0) continue;
        if (line[0] != ':') {
            fprintf(stderr, "hex_load: line %d missing ':'\n", lineno);
            fclose(f); return 1;
        }
        if (len < 11) {
            fprintf(stderr, "hex_load: line %d too short\n", lineno);
            fclose(f); return 1;
        }

        int count = read_byte(line + 1);
        int addr_hi = read_byte(line + 3);
        int addr_lo = read_byte(line + 5);
        int rtype = read_byte(line + 7);
        if (count < 0 || addr_hi < 0 || addr_lo < 0 || rtype < 0) {
            fprintf(stderr, "hex_load: line %d bad header\n", lineno);
            fclose(f); return 1;
        }
        uint16_t addr = (uint16_t)((addr_hi << 8) | addr_lo);

        if ((size_t)(9 + count*2 + 2) > len) {
            fprintf(stderr, "hex_load: line %d truncated\n", lineno);
            fclose(f); return 1;
        }

        /* checksum: two's complement of sum of all bytes including count/addr/type/data */
        int sum = count + addr_hi + addr_lo + rtype;
        uint8_t data[256];
        for (int i = 0; i < count; i++) {
            int b = read_byte(line + 9 + i*2);
            if (b < 0) {
                fprintf(stderr, "hex_load: line %d bad data\n", lineno);
                fclose(f); return 1;
            }
            data[i] = (uint8_t)b;
            sum += b;
        }
        int cksum = read_byte(line + 9 + count*2);
        if (cksum < 0) {
            fprintf(stderr, "hex_load: line %d bad checksum\n", lineno);
            fclose(f); return 1;
        }
        if (((sum + cksum) & 0xFF) != 0) {
            fprintf(stderr, "hex_load: line %d checksum mismatch\n", lineno);
            fclose(f); return 1;
        }

        switch (rtype) {
        case 0x00: { /* data */
            uint32_t full = seg_base + linear_base + addr;
            for (int i = 0; i < count; i++) {
                uint16_t a = (uint16_t)((full + i) & 0xFFFF);
                if (mode == HEX_MODE_ROM) {
                    mem_rom_store(a, data[i]);
                    note_byte(result, a);
                } else {
                    if (mem_is_rom(a)) {
                        if (result) result->skipped_rom++;
                    } else {
                        mem_write(a, data[i]);
                        note_byte(result, a);
                    }
                }
            }
            break;
        }
        case 0x01: /* EOF */
            fclose(f);
            return 0;
        case 0x02: /* extended segment address (paragraph << 4) */
            if (count != 2) { fprintf(stderr, "hex_load: line %d bad type-02\n", lineno); fclose(f); return 1; }
            seg_base = ((uint32_t)data[0] << 8 | data[1]) << 4;
            break;
        case 0x03: /* start segment address: CS:IP — use IP as PC */
            if (count != 4) { fprintf(stderr, "hex_load: line %d bad type-03\n", lineno); fclose(f); return 1; }
            if (start_addr) *start_addr = (uint16_t)((data[2] << 8) | data[3]);
            break;
        case 0x04: /* extended linear address */
            if (count != 2) { fprintf(stderr, "hex_load: line %d bad type-04\n", lineno); fclose(f); return 1; }
            linear_base = ((uint32_t)data[0] << 8 | data[1]) << 16;
            break;
        case 0x05: /* start linear address: 32-bit EIP — use low 16 bits */
            if (count != 4) { fprintf(stderr, "hex_load: line %d bad type-05\n", lineno); fclose(f); return 1; }
            if (start_addr) *start_addr = (uint16_t)((data[2] << 8) | data[3]);
            break;
        default:
            /* unknown record types are skipped silently */
            break;
        }
    }

    fclose(f);
    /* reached EOF without type-01; accept silently (memon80.hex ends with :00000000 00) */
    return 0;
}
