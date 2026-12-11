#ifndef OBD_H
#define OBD_H

#include <stdint.h>

typedef struct {
  uint8_t pid;
  const char *name;
  const char *unit;
  int decimals;
  int64_t micro;
} obd_pid_t;

typedef struct {
  uint8_t active;
  uint8_t next_seq;
  uint16_t total;
  uint16_t got;
  uint32_t ecu_id;
  uint8_t data[256];
} obd_isotp_rx_t;

typedef struct {
  int complete;
  int send_fc;
  uint32_t fc_id;
  uint8_t fc[8];
  uint32_t ecu_id;
  const uint8_t *data;
  uint16_t len;
} obd_isotp_out_t;

int obd_bitmap_has(uint32_t bitmap, uint8_t pid, uint8_t range_base);
int obd_decode_pid(const uint8_t *msg, uint16_t len, obd_pid_t *out);
void obd_format_dtc(uint16_t code, char out[6]);
int obd_dtc_list(const uint8_t *msg, uint16_t len, uint16_t *codes, int max_codes);

void obd_build_request(uint8_t mode, int has_pid, uint8_t pid, uint8_t out[8]);
void obd_isotp_reset(obd_isotp_rx_t *rx);
void obd_isotp_feed(obd_isotp_rx_t *rx, uint32_t id, const uint8_t data[8],
                    obd_isotp_out_t *out);

#endif
