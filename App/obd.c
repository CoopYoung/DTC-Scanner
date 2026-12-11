#include "obd.h"

#include <string.h>

typedef struct {
  uint8_t pid;
  uint8_t nbytes;
  int decimals;
  const char *name;
  const char *unit;
} pid_def_t;

static const pid_def_t k_pids[] = {
  {0x04, 1, 1, "Engine Load", "%"},
  {0x05, 1, 0, "Coolant", "C"},
  {0x0B, 1, 0, "MAP", "kPa"},
  {0x0C, 2, 2, "Engine RPM", "rpm"},
  {0x0D, 1, 0, "Vehicle Speed", "km/h"},
  {0x0F, 1, 0, "Intake Temp", "C"},
  {0x10, 2, 2, "MAF", "g/s"},
  {0x11, 1, 1, "Throttle", "%"},
  {0x2F, 1, 1, "Fuel Level", "%"},
  {0x42, 2, 3, "Module Voltage", "V"},
};

int obd_bitmap_has(uint32_t bitmap, uint8_t pid, uint8_t range_base)
{
  unsigned index;

  if (pid < range_base) {
    return 0;
  }
  index = (unsigned)(pid - range_base);
  if (index > 31u) {
    return 0;
  }
  return (bitmap & (1u << (31u - index))) != 0u;
}

static const pid_def_t *find_pid(uint8_t pid)
{
  unsigned i;
  for (i = 0; i < (sizeof k_pids / sizeof k_pids[0]); i++) {
    if (k_pids[i].pid == pid) {
      return &k_pids[i];
    }
  }
  return 0;
}

static int64_t scale_pid(uint8_t pid, uint32_t raw)
{
  switch (pid) {
  case 0x04:
  case 0x11:
  case 0x2F:
    return ((int64_t)raw * 100LL * 1000000LL) / 255LL;
  case 0x05:
  case 0x0F:
    return ((int64_t)raw - 40LL) * 1000000LL;
  case 0x0B:
  case 0x0D:
    return (int64_t)raw * 1000000LL;
  case 0x0C:
    return (int64_t)raw * 1000000LL / 4LL;
  case 0x10:
    return (int64_t)raw * 1000000LL / 100LL;
  case 0x42:
    return (int64_t)raw * 1000LL;
  default:
    return 0;
  }
}

int obd_decode_pid(const uint8_t *msg, uint16_t len, obd_pid_t *out)
{
  const pid_def_t *def;
  uint32_t raw;

  if (msg == 0 || out == 0 || len < 3u || msg[0] != 0x41u) {
    return 0;
  }
  def = find_pid(msg[1]);
  if (def == 0 || len < (uint16_t)(2u + def->nbytes)) {
    return 0;
  }
  raw = msg[2];
  if (def->nbytes == 2u) {
    raw = ((uint32_t)msg[2] << 8) | msg[3];
  }
  out->pid = def->pid;
  out->name = def->name;
  out->unit = def->unit;
  out->decimals = def->decimals;
  out->micro = scale_pid(def->pid, raw);
  return 1;
}

void obd_format_dtc(uint16_t code, char out[6])
{
  static const char sys[] = "PCBU";
  static const char hex[] = "0123456789ABCDEF";

  out[0] = sys[(code >> 14) & 3u];
  out[1] = (char)('0' + ((code >> 12) & 3u));
  out[2] = hex[(code >> 8) & 0xFu];
  out[3] = hex[(code >> 4) & 0xFu];
  out[4] = hex[code & 0xFu];
  out[5] = '\0';
}

int obd_dtc_list(const uint8_t *msg, uint16_t len, uint16_t *codes, int max_codes)
{
  uint16_t i;
  int n = 0;

  if (msg == 0 || codes == 0 || max_codes <= 0 || len < 1u || msg[0] != 0x43u) {
    return -1;
  }
  for (i = 1u; i + 1u < len && n < max_codes; i = (uint16_t)(i + 2u)) {
    uint16_t code = (uint16_t)(((uint16_t)msg[i] << 8) | msg[i + 1u]);
    if (code == 0u) {
      continue;
    }
    codes[n++] = code;
  }
  return n;
}

void obd_build_request(uint8_t mode, int has_pid, uint8_t pid, uint8_t out[8])
{
  memset(out, 0, 8);
  if (has_pid) {
    out[0] = 0x02;
    out[1] = mode;
    out[2] = pid;
  } else {
    out[0] = 0x01;
    out[1] = mode;
  }
}

void obd_isotp_reset(obd_isotp_rx_t *rx)
{
  memset(rx, 0, sizeof(*rx));
}

void obd_isotp_feed(obd_isotp_rx_t *rx, uint32_t id, const uint8_t data[8],
                    obd_isotp_out_t *out)
{
  uint8_t type;
  uint8_t pci;

  memset(out, 0, sizeof(*out));
  if (id < 0x7E8u || id > 0x7EFu) {
    return;
  }
  pci = data[0];
  type = (uint8_t)(pci >> 4);
  if (type == 0u) {
    uint8_t n = (uint8_t)(pci & 0x0Fu);
    if (n > 7u) {
      return;
    }
    memcpy(rx->data, &data[1], n);
    rx->active = 0;
    rx->total = n;
    out->complete = 1;
    out->ecu_id = id;
    out->data = rx->data;
    out->len = n;
    return;
  }
  if (type == 1u) {
    uint16_t total = (uint16_t)(((uint16_t)(pci & 0x0Fu) << 8) | data[1]);
    uint16_t ncopy;
    if (total == 0u || total > sizeof(rx->data)) {
      rx->active = 0;
      return;
    }
    ncopy = total < 6u ? total : 6u;
    memcpy(rx->data, &data[2], ncopy);
    rx->got = ncopy;
    rx->total = total;
    rx->next_seq = 1;
    rx->ecu_id = id;
    rx->active = (ncopy < total) ? 1u : 0u;
    if (!rx->active) {
      out->complete = 1;
      out->ecu_id = id;
      out->data = rx->data;
      out->len = total;
      return;
    }
    out->send_fc = 1;
    out->fc_id = 0x7E0u + (id - 0x7E8u);
    out->fc[0] = 0x30;
    out->ecu_id = id;
    return;
  }
  if (type == 2u) {
    uint8_t seq = (uint8_t)(pci & 0x0Fu);
    uint16_t remain;
    uint8_t ncopy;
    if (!rx->active || id != rx->ecu_id) {
      return;
    }
    if (seq != (uint8_t)(rx->next_seq & 0x0Fu)) {
      rx->active = 0;
      return;
    }
    remain = (uint16_t)(rx->total - rx->got);
    ncopy = remain > 7u ? 7u : (uint8_t)remain;
    memcpy(&rx->data[rx->got], &data[1], ncopy);
    rx->got = (uint16_t)(rx->got + ncopy);
    rx->next_seq++;
    if (rx->got >= rx->total) {
      rx->active = 0;
      out->complete = 1;
      out->ecu_id = id;
      out->data = rx->data;
      out->len = rx->total;
    }
  }
}
