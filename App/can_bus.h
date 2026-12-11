#ifndef CAN_BUS_H
#define CAN_BUS_H

#include <stdint.h>

typedef struct {
  uint32_t id;
  uint8_t extended;
  uint8_t dlc;
  uint8_t data[8];
} can_frame_t;

void can_bus_init(void);
void can_bus_configure(uint32_t bitrate, int active);
void can_bus_flush(void);
int can_bus_pop(can_frame_t *frame);
int can_bus_send(const can_frame_t *frame);
uint32_t can_bus_rx_error_count(void);
uint32_t can_bus_drop_count(void);
uint32_t can_bus_rx_count(void);

#endif
