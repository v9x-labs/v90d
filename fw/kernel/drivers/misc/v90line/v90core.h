/* SPDX-License-Identifier: GPL-2.0 */
#ifndef V90LINE_V90CORE_H
#define V90LINE_V90CORE_H
#include <linux/device.h>
#include "pump.h"

extern int v90core_on;			/* the core runs; changed with interrupts off */
void v90core_tick(void);
int v90core_register(struct device *dev);
/* For the line driver, with its lock held. A port whose samples go through
 * the core, or that left records: 1 one is ready, -1 none yet, 0 neither. */
int v90core_port_state(int port);
int v90core_record(int port, u8 *rec);	/* 1: C2_RECORD octets */
void v90core_drop(int port);		/* the port starts afresh */
void v90core_unregister(void);

/* the line driver's: the port's pump if it receives in linear format, else NULL */
pump_t *v90line_pump(int port);

/* once an interrupt of the line, after the samples have been handled */
static inline void v90core_irq(void)
{
	if (v90core_on)
		v90core_tick();
}
#endif
