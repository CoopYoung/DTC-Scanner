#ifndef J1939_H
#define J1939_H

#include <stdint.h>

#define J1939_PGN_TP_CM 60416u
#define J1939_PGN_TP_DT 60160u
#define J1939_PGN_DM1 65226u

#define J1939_BAM_SESSIONS 4
#define J1939_BAM_MAX_BYTES 1785
#define J1939_DM1_MAX 32

enum {
  J1939_VALUE_OK = 0,
  J1939_VALUE_NA = 1,
  J1939_VALUE_ERROR = 2
};

enum {
  J1939_EVT_MSG = 0,
  J1939_EVT_RTS_SKIPPED = 1,
  J1939_EVT_BAM_TIMEOUT = 2
};

typedef struct {
  uint8_t priority;
  uint8_t dp;
  uint8_t pf;
  uint8_t ps;
  uint8_t sa;
  uint32_t pgn;
} j1939_id_t;

typedef struct {
  uint16_t spn;
  const char *name;
  const char *unit;
  int status;
  int decimals;
  int64_t micro;
} j1939_spn_value_t;

typedef struct {
  uint32_t spn;
  uint8_t fmi;
  uint8_t oc;
  uint8_t cm;
} j1939_dtc_t;

typedef struct {
  uint8_t mil;
  uint8_t red;
  uint8_t amber;
  uint8_t protect;
  int dtc_count;
  int truncated;
  j1939_dtc_t dtc[J1939_DM1_MAX];
} j1939_dm1_t;

typedef struct {
  int kind;
  uint32_t pgn;
  uint8_t sa;
  uint8_t priority;
  uint8_t dest;
  const uint8_t *data;
  uint16_t len;
} j1939_evt_t;

typedef void (*j1939_evt_fn)(const j1939_evt_t *evt, void *user);

typedef struct {
  uint8_t active;
  uint8_t sa;
  uint8_t priority;
  uint8_t next_seq;
  uint8_t total_packets;
  uint16_t total_bytes;
  uint16_t got;
  uint32_t pgn;
  uint32_t last_ms;
  uint8_t data[J1939_BAM_MAX_BYTES];
} j1939_bam_t;

typedef struct {
  j1939_evt_fn cb;
  void *user;
  j1939_bam_t bam[J1939_BAM_SESSIONS];
} j1939_ctx_t;

void j1939_decode_id(uint32_t can_id, j1939_id_t *out);
const char *j1939_pgn_name(uint32_t pgn);
int j1939_decode_spns(uint32_t pgn, const uint8_t *data, uint16_t len,
                      j1939_spn_value_t *out, int max_out);
int j1939_decode_dm1(const uint8_t *data, uint16_t len, j1939_dm1_t *out);

void j1939_init(j1939_ctx_t *ctx, j1939_evt_fn cb, void *user);
void j1939_on_frame(j1939_ctx_t *ctx, uint32_t can_id, const uint8_t *data,
                    uint8_t dlc, uint32_t time_ms);
void j1939_tick(j1939_ctx_t *ctx, uint32_t time_ms);

#endif
