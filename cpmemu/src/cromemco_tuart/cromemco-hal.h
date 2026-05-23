/*
 * cromemco-hal.h
 *
 * Copyright (C) 2022 by David McNaughton
 *
 * Cromemco TU-ART hardware abstraction layer
 *
 * History:
 * 9-JUL-2022	1.0	Initial Release
 *
 */

#ifndef CROMEMCO_HAL_INC
#define CROMEMCO_HAL_INC

#include "sim.h"   /* for BYTE - cpmemu shim, not upstream Z80pack sim.h */

enum tuart_port {
	TUART0A,
	TUART1A,
	TUART1B,
    MAX_TUART_PORT
};

typedef enum tuart_port tuart_port_t;

enum hal_dev {
    WEBTTYDEV,
    WEBTTY2DEV,
    WEBTTY3DEV,
    WEBPTRDEV,
    STDIODEV,
    SCKTSRV1DEV,
    SCKTSRV2DEV,
    MODEMDEV,
    NULLDEV,
    MAX_HAL_DEV
};

struct hal_device {
    const char *name;
    int fallthrough;
    int device_id;
	int	(*alive)(int dev);
	void (*status)(int dev, BYTE *stat);
	int (*in)(int dev);
	void (*out)(int dev, BYTE);
};

typedef struct hal_device hal_device_t;

extern void hal_reset(void);

extern void hal_status_in(tuart_port_t dev, BYTE *stat);
extern int hal_data_in(tuart_port_t dev);
extern void hal_data_out(tuart_port_t dev, BYTE data);
extern int hal_alive(tuart_port_t dev);

/* cpmemu extensions: wire a serial_backend_t to a TUART port, and
 * periodically poke the chip's TBE/RDA flags from the main loop.
 * cromemco_hal_tick replaces upstream Z80pack's 1ms timing thread —
 * the chip never re-arms TBE on its own after a data_out, so without
 * this poll the second character would hang forever. */
struct serial_backend;
extern void cromemco_hal_attach_backend(tuart_port_t dev,
                                        struct serial_backend *be);
extern void cromemco_hal_tick(void);

extern const char *tuart_port_name[MAX_TUART_PORT];
extern hal_device_t tuart[MAX_TUART_PORT][MAX_HAL_DEV];

#endif
