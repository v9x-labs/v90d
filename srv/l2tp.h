#ifndef V90D_L2TP_H
#define V90D_L2TP_H
#include <stdint.h>
#include <stddef.h>
void l2tp_poll(uint32_t now);
void l2tp_from_modem(void *ctx, const uint8_t *oct, size_t n);
void l2tp_stop(void);
#endif
