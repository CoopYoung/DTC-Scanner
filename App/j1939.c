#include "j1939.h"

#include <string.h>

typedef struct {
  uint16_t spn;
  const char *name;
  const char *unit;
  uint8_t byte_index;
  uint8_t bit_len;
  int32_t scale_num;
  int32_t scale_den;
  int32_t offset;
  uint8_t decimals;
} spn_def_t;

typedef struct {
  uint32_t pgn;
  const char *name;
  const spn_def_t *spns;
  uint8_t nspn;
} pgn_def_t;

/* SAE byte numbers below are 1-based. The table stores 0-based indexes. */
static const spn_def_t k_eec1[] = {
  {512, "Driver Demand Torque", "%", 1, 8, 1, 1, -125, 0},
  {513, "Actual Engine Torque", "%", 2, 8, 1, 1, -125, 0},
  {190, "Engine Speed", "rpm", 3, 16, 1, 8, 0, 3},
};

static const spn_def_t k_eec2[] = {
  {91, "Accel Pedal", "%", 1, 8, 2, 5, 0, 1},
  {92, "Engine Load", "%", 2, 8, 1, 1, 0, 0},
};

static const spn_def_t k_ccvs[] = {
  {84, "Wheel Speed", "km/h", 1, 16, 1, 256, 0, 3},
};

static const spn_def_t k_et1[] = {
  {110, "Coolant Temp", "C", 0, 8, 1, 1, -40, 0},
  {175, "Oil Temp", "C", 2, 16, 1, 32, -273, 3},
};

static const spn_def_t k_efl[] = {
  {94, "Fuel Pressure", "kPa", 0, 8, 4, 1, 0, 0},
  {100, "Oil Pressure", "kPa", 3, 8, 4, 1, 0, 0},
};

static const spn_def_t k_vep1[] = {
  {168, "Battery Potential", "V", 4, 16, 1, 20, 0, 3},
};

static const spn_def_t k_lfe[] = {
  {183, "Fuel Rate", "L/h", 0, 16, 1, 20, 0, 3},
};

static const spn_def_t k_dd[] = {
  {96, "Fuel Level", "%", 1, 8, 2, 5, 0, 1},
};

static const pgn_def_t k_pgns[] = {
  {61444u, "EEC1", k_eec1, 3},
  {61443u, "EEC2", k_eec2, 2},
  {65265u, "CCVS", k_ccvs, 1},
  {65262u, "ET1", k_et1, 2},
  {65263u, "EFL/P1", k_efl, 2},
  {65271u, "VEP1", k_vep1, 1},
  {65266u, "LFE", k_lfe, 1},
  {65276u, "DD", k_dd, 1},
  {J1939_PGN_DM1, "DM1", 0, 0},
};

static const pgn_def_t *find_pgn(uint32_t pgn)
{
  unsigned i;

  for (i = 0; i < (sizeof k_pgns / sizeof k_pgns[0]); i++) {
    if (k_pgns[i].pgn == pgn) {
      return &k_pgns[i];
    }
  }
  return 0;
}

void j1939_decode_id(uint32_t can_id, j1939_id_t *out)
{
  out->sa = (uint8_t)(can_id & 0xFFu);
  out->ps = (uint8_t)((can_id >> 8) & 0xFFu);
  out->pf = (uint8_t)((can_id >> 16) & 0xFFu);
  out->dp = (uint8_t)((can_id >> 24) & 0x01u);
  out->priority = (uint8_t)((can_id >> 26) & 0x07u);
  if (out->pf < 240u) {
    out->pgn = ((uint32_t)out->dp << 16) | ((uint32_t)out->pf << 8);
  } else {
    out->pgn = ((uint32_t)out->dp << 16) | ((uint32_t)out->pf << 8) | out->ps;
  }
}

const char *j1939_pgn_name(uint32_t pgn)
{
  const pgn_def_t *def = find_pgn(pgn);
  return def ? def->name : 0;
}

static uint32_t read_raw(const uint8_t *data, uint8_t index, uint8_t bit_len)
{
  uint32_t raw = data[index];
  if (bit_len > 8u) {
    raw |= (uint32_t)data[index + 1u] << 8;
  }
  return raw;
}

int j1939_decode_spns(uint32_t pgn, const uint8_t *data, uint16_t len,
                      j1939_spn_value_t *out, int max_out)
{
  const pgn_def_t *def = find_pgn(pgn);
  int n = 0;
  uint8_t i;

  if (def == 0 || out == 0 || max_out <= 0) {
    return 0;
  }
  for (i = 0; i < def->nspn && n < max_out; i++) {
    const spn_def_t *spn = &def->spns[i];
    uint16_t need = (uint16_t)spn->byte_index + (spn->bit_len > 8u ? 2u : 1u);
    uint32_t raw;
    uint32_t na;
    j1939_spn_value_t *slot = &out[n];

    if (len < need) {
      continue;
    }
    raw = read_raw(data, spn->byte_index, spn->bit_len);
    na = (spn->bit_len >= 31u) ? 0xFFFFFFFFu : ((1u << spn->bit_len) - 1u);
    slot->spn = spn->spn;
    slot->name = spn->name;
    slot->unit = spn->unit;
    slot->decimals = spn->decimals;
    slot->micro = 0;
    if (raw == na) {
      slot->status = J1939_VALUE_NA;
    } else if (raw == na - 1u) {
      slot->status = J1939_VALUE_ERROR;
    } else {
      slot->status = J1939_VALUE_OK;
      slot->micro = ((int64_t)raw * spn->scale_num * 1000000LL) / spn->scale_den
                    + (int64_t)spn->offset * 1000000LL;
    }
    n++;
  }
  return n;
}

int j1939_decode_dm1(const uint8_t *data, uint16_t len, j1939_dm1_t *out)
{
  uint16_t off;

  if (out == 0 || data == 0 || len < 2u) {
    return -1;
  }
  memset(out, 0, sizeof(*out));
  out->protect = (uint8_t)(data[0] & 0x03u);
  out->amber = (uint8_t)((data[0] >> 2) & 0x03u);
  out->red = (uint8_t)((data[0] >> 4) & 0x03u);
  out->mil = (uint8_t)((data[0] >> 6) & 0x03u);

  for (off = 2u; off + 4u <= len; off = (uint16_t)(off + 4u)) {
    const uint8_t *b = &data[off];
    uint32_t spn;
    int empty;
    int na;

    if (out->dtc_count >= J1939_DM1_MAX) {
      out->truncated = 1;
      break;
    }
    empty = (b[0] == 0u && b[1] == 0u && b[2] == 0u && b[3] == 0u);
    na = (b[0] == 0xFFu && b[1] == 0xFFu && b[2] == 0xFFu && b[3] == 0xFFu);
    if (empty || na) {
      continue;
    }
    /* Version 4: SPN is 19 bits, little-endian, with the top 3 bits in byte 3. */
    spn = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)(b[2] & 0xE0u) << 11);
    out->dtc[out->dtc_count].spn = spn;
    out->dtc[out->dtc_count].fmi = (uint8_t)(b[2] & 0x1Fu);
    out->dtc[out->dtc_count].cm = (uint8_t)(b[3] >> 7);
    out->dtc[out->dtc_count].oc = (uint8_t)(b[3] & 0x7Fu);
    out->dtc_count++;
  }
  return 0;
}

static void emit(j1939_ctx_t *ctx, const j1939_evt_t *evt)
{
  if (ctx->cb != 0) {
    ctx->cb(evt, ctx->user);
  }
}

static j1939_bam_t *find_bam(j1939_ctx_t *ctx, uint8_t sa)
{
  int i;
  for (i = 0; i < J1939_BAM_SESSIONS; i++) {
    if (ctx->bam[i].active && ctx->bam[i].sa == sa) {
      return &ctx->bam[i];
    }
  }
  return 0;
}

static j1939_bam_t *alloc_bam(j1939_ctx_t *ctx)
{
  int i;
  for (i = 0; i < J1939_BAM_SESSIONS; i++) {
    if (!ctx->bam[i].active) {
      return &ctx->bam[i];
    }
  }
  return &ctx->bam[0];
}

static void deliver_bam(j1939_ctx_t *ctx, j1939_bam_t *bam)
{
  j1939_evt_t evt;

  bam->active = 0;
  memset(&evt, 0, sizeof(evt));
  evt.kind = J1939_EVT_MSG;
  evt.pgn = bam->pgn;
  evt.sa = bam->sa;
  evt.priority = bam->priority;
  evt.data = bam->data;
  evt.len = bam->total_bytes;
  emit(ctx, &evt);
}

static void handle_cm(j1939_ctx_t *ctx, const j1939_id_t *id, const uint8_t *data,
                      uint32_t time_ms)
{
  uint8_t control = data[0];
  uint16_t total = (uint16_t)(data[1] | ((uint16_t)data[2] << 8));
  uint8_t packets = data[3];
  uint32_t pgn = (uint32_t)data[5] | ((uint32_t)data[6] << 8) | ((uint32_t)data[7] << 16);
  j1939_bam_t *bam;

  if (control == 16u) {
    j1939_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.kind = J1939_EVT_RTS_SKIPPED;
    evt.pgn = pgn;
    evt.sa = id->sa;
    evt.priority = id->priority;
    evt.dest = id->ps;
    emit(ctx, &evt);
    return;
  }
  if (control == 255u) {
    bam = find_bam(ctx, id->sa);
    if (bam != 0) {
      bam->active = 0;
    }
    return;
  }
  if (control != 32u) {
    return;
  }
  if (total == 0u || total > J1939_BAM_MAX_BYTES || packets == 0u) {
    return;
  }
  bam = find_bam(ctx, id->sa);
  if (bam == 0) {
    bam = alloc_bam(ctx);
  }
  memset(bam, 0, sizeof(*bam));
  bam->active = 1;
  bam->sa = id->sa;
  bam->priority = id->priority;
  bam->next_seq = 1;
  bam->total_packets = packets;
  bam->total_bytes = total;
  bam->pgn = pgn;
  bam->last_ms = time_ms;
}

static void handle_dt(j1939_ctx_t *ctx, const j1939_id_t *id, const uint8_t *data)
{
  j1939_bam_t *bam = find_bam(ctx, id->sa);
  uint16_t remain;
  uint8_t ncopy;
  uint8_t seq;

  if (bam == 0) {
    return;
  }
  seq = data[0];
  if (seq != bam->next_seq) {
    bam->active = 0;
    return;
  }
  remain = (uint16_t)(bam->total_bytes - bam->got);
  ncopy = remain > 7u ? 7u : (uint8_t)remain;
  memcpy(&bam->data[bam->got], &data[1], ncopy);
  bam->got = (uint16_t)(bam->got + ncopy);
  bam->next_seq++;
  if (bam->got >= bam->total_bytes || bam->next_seq > bam->total_packets) {
    deliver_bam(ctx, bam);
  }
}

void j1939_init(j1939_ctx_t *ctx, j1939_evt_fn cb, void *user)
{
  memset(ctx, 0, sizeof(*ctx));
  ctx->cb = cb;
  ctx->user = user;
}

void j1939_on_frame(j1939_ctx_t *ctx, uint32_t can_id, const uint8_t *data,
                    uint8_t dlc, uint32_t time_ms)
{
  j1939_id_t id;
  j1939_evt_t evt;

  j1939_decode_id(can_id, &id);
  if ((id.pgn == J1939_PGN_TP_CM || id.pgn == J1939_PGN_TP_DT) && dlc >= 8u) {
    if (id.pgn == J1939_PGN_TP_CM) {
      handle_cm(ctx, &id, data, time_ms);
    } else {
      handle_dt(ctx, &id, data);
      if (find_bam(ctx, id.sa) != 0) {
        find_bam(ctx, id.sa)->last_ms = time_ms;
      }
    }
    return;
  }

  memset(&evt, 0, sizeof(evt));
  evt.kind = J1939_EVT_MSG;
  evt.pgn = id.pgn;
  evt.sa = id.sa;
  evt.priority = id.priority;
  evt.dest = id.ps;
  evt.data = data;
  evt.len = dlc;
  emit(ctx, &evt);
}

void j1939_tick(j1939_ctx_t *ctx, uint32_t time_ms)
{
  int i;

  for (i = 0; i < J1939_BAM_SESSIONS; i++) {
    j1939_bam_t *bam = &ctx->bam[i];
    j1939_evt_t evt;

    if (!bam->active) {
      continue;
    }
    if ((uint32_t)(time_ms - bam->last_ms) < 750u) {
      continue;
    }
    memset(&evt, 0, sizeof(evt));
    evt.kind = J1939_EVT_BAM_TIMEOUT;
    evt.pgn = bam->pgn;
    evt.sa = bam->sa;
    evt.priority = bam->priority;
    bam->active = 0;
    emit(ctx, &evt);
  }
}
