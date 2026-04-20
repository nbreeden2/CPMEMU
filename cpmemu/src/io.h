#ifndef CPMEMU_IO_H
#define CPMEMU_IO_H

#include <stdint.h>

uint8_t io_in (uint8_t port);
void    io_out(uint8_t port, uint8_t value);

#endif
