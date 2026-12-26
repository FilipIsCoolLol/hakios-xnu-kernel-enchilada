/* Enchilada RMI bus adapter, usable with a simulated GENI transport. */
#ifndef HAKIOS_ENCHILADA_TOUCH_BUS_H
#define HAKIOS_ENCHILADA_TOUCH_BUS_H
#include "enchilada_geni_i2c.h"
#include "enchilada_rmi4.h"

struct ftb_rmi_link {struct geni_i2c *i2c; uint8_t addr; int last;};
static inline int ftb_rmi_read(void *ctx, uint8_t reg, uint8_t *buf, size_t len) {
    struct ftb_rmi_link *l = (struct ftb_rmi_link *)ctx;
    if (!l || !l->i2c || !buf || !len || len > RMI_STRUCT_MAX) return RMI_ERR_PARAM;
    return l->last = geni_i2c_write_read(l->i2c, l->addr, &reg, 1, buf, len);
}
static inline int ftb_rmi_write(void *ctx, uint8_t reg, const uint8_t *buf, size_t len) {
    struct ftb_rmi_link *l = (struct ftb_rmi_link *)ctx;
    uint8_t msg[64];
    if (!l || !l->i2c || !buf || !len) return RMI_ERR_PARAM;
    if (len > sizeof msg - 1) return l->last = GI2C_ERR_PARAM;
    msg[0] = reg;
    for (size_t i = 0; i < len; i++) msg[1 + i] = buf[i];
    return l->last = geni_i2c_write(l->i2c, l->addr, msg, len + 1, 1);
}

#endif
