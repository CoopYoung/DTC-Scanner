#include "vehicle.h"

#include "can_bus.h"
#include "j1939.h"
#include "obd.h"

#include "main.h"

#include <stdio.h>
#include <string.h>

enum {
  PHASE_LISTEN = 0,
  PHASE_REQ_WAIT,
  PHASE_RUN_J1939,
  PHASE_RUN_OBD,
  PHASE_GAP
};

enum {
  TRY_250_J1939 = 0,
  TRY_500_OBD,
  TRY_250_OBD
};

enum {
  OBD_NEED_00 = 0,
  OBD_NEED_20,
  OBD_NEED_40,
  OBD_POLL
};

static const uint8_t k_poll_pids[] = {
  0x0C, 0x0D, 0x05, 0x0F, 0x04, 0x11, 0x0B, 0x10, 0x2F, 0x42
};
#define POLL_PID_COUNT ((int)(sizeof k_poll_pids / sizeof k_poll_pids[0]))

static int g_phase;
static int g_step;
static uint32_t g_baud;
static const char *g_mode = "PROBE";
static uint32_t t_mark;
static uint32_t stat_ms;
static uint32_t ext_count;
static uint32_t std_count;

static j1939_ctx_t jctx;

static obd_isotp_rx_t iso;
static int obd_phase;
static int obd_wait;
static uint8_t obd_wait_mode;
static uint8_t obd_idx;
static uint32_t obd_wait_since;
static uint32_t obd_last_tx;
static uint32_t obd_dtc_ms;
static uint32_t map00;
static uint32_t map20;
static uint32_t map40;
static int64_t pid_micro[POLL_PID_COUNT];
static uint8_t pid_seen[POLL_PID_COUNT];
static uint32_t pid_ms[POLL_PID_COUNT];

typedef struct {
  uint32_t key;
  uint32_t sig;
  uint32_t last_ms;
  uint16_t suppressed;
  uint8_t used;
} gate_slot_t;

static gate_slot_t gates[16];
static unsigned gate_next;

static void print_micro(int64_t micro, int decimals)
{
  int neg = 0;
  uint64_t mag;
  uint32_t whole;
  uint32_t frac;
  uint32_t div;
  int drop;

  if (micro < 0) {
    neg = 1;
    micro = -micro;
  }
  mag = (uint64_t)micro;
  whole = (uint32_t)(mag / 1000000ULL);
  frac = (uint32_t)(mag % 1000000ULL);
  if (neg) {
    printf("-");
  }
  if (decimals <= 0) {
    printf("%lu", (unsigned long)whole);
    return;
  }
  drop = 6 - decimals;
  while (drop-- > 0) {
    frac /= 10u;
  }
  printf("%lu.", (unsigned long)whole);
  div = 1u;
  for (drop = 1; drop < decimals; drop++) {
    div *= 10u;
  }
  while (div > 0u) {
    printf("%lu", (unsigned long)(frac / div));
    frac %= div;
    div /= 10u;
  }
}

static const char *lamp_text(uint8_t value)
{
  switch (value) {
  case 0:
    return "off";
  case 1:
    return "on";
  case 3:
    return "n/a";
  default:
    return "reserved";
  }
}

static uint32_t payload_sig(const uint8_t *data, uint16_t len)
{
  uint32_t sig = len;
  uint16_t i;

  for (i = 0; i < len; i++) {
    sig = sig * 167u + data[i];
  }
  return sig;
}

static int gate_allow(uint32_t key, uint32_t sig, uint32_t now, int force,
                      uint16_t *suppressed)
{
  unsigned i;
  gate_slot_t *slot = 0;

  *suppressed = 0;
  for (i = 0; i < (sizeof gates / sizeof gates[0]); i++) {
    if (gates[i].used && gates[i].key == key) {
      slot = &gates[i];
      break;
    }
  }
  if (slot == 0) {
    slot = &gates[gate_next];
    gate_next = (gate_next + 1u) % (sizeof gates / sizeof gates[0]);
    slot->used = 0;
  }
  if (!force && slot->used && slot->sig == sig &&
      (uint32_t)(now - slot->last_ms) < 500u) {
    if (slot->suppressed < 65535u) {
      slot->suppressed++;
    }
    return 0;
  }
  *suppressed = slot->used ? slot->suppressed : 0u;
  slot->used = 1;
  slot->key = key;
  slot->sig = sig;
  slot->last_ms = now;
  slot->suppressed = 0;
  return 1;
}

static void print_spn(const j1939_spn_value_t *spn)
{
  printf("  SPN %u %s = ", (unsigned)spn->spn, spn->name);
  if (spn->status == J1939_VALUE_NA) {
    printf("n/a\r\n");
  } else if (spn->status == J1939_VALUE_ERROR) {
    printf("error\r\n");
  } else {
    print_micro(spn->micro, spn->decimals);
    printf(" %s\r\n", spn->unit);
  }
}

static void on_j1939(const j1939_evt_t *evt, void *user)
{
  uint32_t now = HAL_GetTick();
  uint16_t suppressed = 0;
  uint32_t key;
  int force;
  const char *name;

  (void)user;
  if (evt->kind == J1939_EVT_RTS_SKIPPED) {
    printf("J1939 TP RTS SA 0x%02X dest 0x%02X PGN %lu not reassembled\r\n",
           evt->sa, evt->dest, (unsigned long)evt->pgn);
    fflush(stdout);
    return;
  }
  if (evt->kind == J1939_EVT_BAM_TIMEOUT) {
    printf("J1939 BAM timeout SA 0x%02X PGN %lu\r\n",
           evt->sa, (unsigned long)evt->pgn);
    fflush(stdout);
    return;
  }

  key = (evt->pgn << 8) | evt->sa;
  force = (evt->pgn == J1939_PGN_DM1);
  if (!gate_allow(key, payload_sig(evt->data, evt->len), now, force, &suppressed)) {
    return;
  }

  name = j1939_pgn_name(evt->pgn);
  printf("J1939 PGN %lu", (unsigned long)evt->pgn);
  if (name != 0) {
    printf(" %s", name);
  }
  printf(" SA 0x%02X pri %u\r\n", evt->sa, evt->priority);
  if (suppressed > 0u) {
    printf("  (suppressed %u)\r\n", (unsigned)suppressed);
  }

  if (evt->pgn == J1939_PGN_DM1) {
    j1939_dm1_t dm1;
    int i;
    if (j1939_decode_dm1(evt->data, evt->len, &dm1) == 0) {
      printf("  lamps MIL=%s RSL=%s AWL=%s PROT=%s\r\n",
             lamp_text(dm1.mil), lamp_text(dm1.red),
             lamp_text(dm1.amber), lamp_text(dm1.protect));
      if (dm1.dtc_count == 0) {
        printf("  DTC none\r\n");
      }
      for (i = 0; i < dm1.dtc_count; i++) {
        printf("  DTC SPN %lu FMI %u OC %u\r\n",
               (unsigned long)dm1.dtc[i].spn,
               dm1.dtc[i].fmi, dm1.dtc[i].oc);
      }
      if (dm1.truncated) {
        printf("  DTC list truncated\r\n");
      }
    }
  } else {
    j1939_spn_value_t spns[8];
    int n = j1939_decode_spns(evt->pgn, evt->data, evt->len, spns, 8);
    int i;
    if (n > 0) {
      for (i = 0; i < n; i++) {
        print_spn(&spns[i]);
      }
    } else {
      uint16_t i;
      uint16_t show = evt->len > 24u ? 24u : evt->len;
      printf("  raw:");
      for (i = 0; i < show; i++) {
        printf(" %02X", evt->data[i]);
      }
      if (evt->len > show) {
        printf(" ...");
      }
      printf("\r\n");
    }
  }
  fflush(stdout);
}

static int pid_supported(uint8_t pid)
{
  if (pid >= 0x01u && pid <= 0x20u) {
    return obd_bitmap_has(map00, pid, 0x01);
  }
  if (pid >= 0x21u && pid <= 0x40u) {
    return obd_bitmap_has(map20, pid, 0x21);
  }
  if (pid >= 0x41u && pid <= 0x60u) {
    return obd_bitmap_has(map40, pid, 0x41);
  }
  return 0;
}

static int pid_index(uint8_t pid)
{
  int i;
  for (i = 0; i < POLL_PID_COUNT; i++) {
    if (k_poll_pids[i] == pid) {
      return i;
    }
  }
  return -1;
}

static void send_obd(uint8_t mode, int has_pid, uint8_t pid)
{
  can_frame_t frame;

  memset(&frame, 0, sizeof(frame));
  frame.id = 0x7DF;
  frame.dlc = 8;
  obd_build_request(mode, has_pid, pid, frame.data);
  can_bus_send(&frame);
  obd_wait = 1;
  obd_wait_mode = mode;
  obd_wait_since = HAL_GetTick();
  obd_last_tx = obd_wait_since;
}

static void on_obd_payload(uint32_t ecu, const uint8_t *msg, uint16_t len, uint32_t now)
{
  obd_wait = 0;
  if (len == 0u) {
    return;
  }
  if (msg[0] == 0x7Fu && len >= 3u) {
    printf("OBD ECU %03lX NRC mode %02X code %02X\r\n",
           (unsigned long)ecu, msg[1], msg[2]);
    fflush(stdout);
    return;
  }
  if (msg[0] == 0x41u && len >= 6u && (msg[1] == 0x00u || msg[1] == 0x20u || msg[1] == 0x40u)) {
    uint32_t map = ((uint32_t)msg[2] << 24) | ((uint32_t)msg[3] << 16) |
                   ((uint32_t)msg[4] << 8) | msg[5];
    printf("OBD ECU %03lX PID %02X supported = %08lX\r\n",
           (unsigned long)ecu, msg[1], (unsigned long)map);
    if (msg[1] == 0x00u) {
      map00 = map;
      obd_phase = obd_bitmap_has(map, 0x20, 0x01) ? OBD_NEED_20 : OBD_POLL;
    } else if (msg[1] == 0x20u) {
      map20 = map;
      obd_phase = obd_bitmap_has(map, 0x40, 0x21) ? OBD_NEED_40 : OBD_POLL;
    } else {
      map40 = map;
      obd_phase = OBD_POLL;
    }
    fflush(stdout);
    return;
  }
  if (msg[0] == 0x41u) {
    obd_pid_t value;
    int index;
    if (!obd_decode_pid(msg, len, &value)) {
      return;
    }
    index = pid_index(value.pid);
    if (index >= 0 && !((!pid_seen[index]) || pid_micro[index] != value.micro ||
                        (uint32_t)(now - pid_ms[index]) >= 500u)) {
      return;
    }
    if (index >= 0) {
      pid_seen[index] = 1;
      pid_micro[index] = value.micro;
      pid_ms[index] = now;
    }
    printf("OBD ECU %03lX PID %02X %s = ", (unsigned long)ecu, value.pid, value.name);
    print_micro(value.micro, value.decimals);
    printf(" %s\r\n", value.unit);
    fflush(stdout);
    return;
  }
  if (msg[0] == 0x43u) {
    uint16_t codes[16];
    int n = obd_dtc_list(msg, len, codes, 16);
    int i;
    if (n < 0) {
      return;
    }
    if (n == 0) {
      printf("OBD ECU %03lX DTC none\r\n", (unsigned long)ecu);
    }
    for (i = 0; i < n; i++) {
      char text[6];
      obd_format_dtc(codes[i], text);
      printf("OBD ECU %03lX DTC %s\r\n", (unsigned long)ecu, text);
    }
    fflush(stdout);
  }
}

static void handle_obd_frame(const can_frame_t *frame, uint32_t now)
{
  obd_isotp_out_t out;

  if (frame->extended) {
    return;
  }
  obd_isotp_feed(&iso, frame->id, frame->data, &out);
  if (out.send_fc) {
    can_frame_t fc;
    memset(&fc, 0, sizeof(fc));
    fc.id = out.fc_id;
    fc.dlc = 8;
    memcpy(fc.data, out.fc, 8);
    can_bus_send(&fc);
  }
  if (out.complete && out.data != 0) {
    on_obd_payload(out.ecu_id, out.data, out.len, now);
  }
}

static void obd_poll(uint32_t now)
{
  int tries;

  if (obd_wait) {
    if ((uint32_t)(now - obd_wait_since) < 100u) {
      return;
    }
    obd_wait = 0;
    if (obd_phase == OBD_POLL && obd_wait_mode == 0x01u) {
      obd_idx = (uint8_t)((obd_idx + 1) % POLL_PID_COUNT);
    }
    return;
  }
  if ((uint32_t)(now - obd_last_tx) < 40u) {
    return;
  }
  if (obd_phase == OBD_NEED_00) {
    send_obd(0x01, 1, 0x00);
    return;
  }
  if (obd_phase == OBD_NEED_20) {
    send_obd(0x01, 1, 0x20);
    return;
  }
  if (obd_phase == OBD_NEED_40) {
    send_obd(0x01, 1, 0x40);
    return;
  }
  if ((uint32_t)(now - obd_dtc_ms) >= 2000u) {
    obd_dtc_ms = now;
    send_obd(0x03, 0, 0);
    return;
  }
  for (tries = 0; tries < POLL_PID_COUNT; tries++) {
    uint8_t pid = k_poll_pids[obd_idx];
    obd_idx = (uint8_t)((obd_idx + 1) % POLL_PID_COUNT);
    if (pid_supported(pid)) {
      send_obd(0x01, 1, pid);
      return;
    }
  }
}

static uint32_t listen_ms(int step)
{
  return step == TRY_250_J1939 ? 750u : 200u;
}

static int tx_is_safe(uint32_t frames, uint32_t err)
{
  if (frames == 0u && err >= 32u) {
    return 0;
  }
  if (frames > 0u && err > frames) {
    return 0;
  }
  return 1;
}

static int j1939_bus_ok(uint32_t ext, uint32_t err)
{
  if (ext < 5u) {
    return 0;
  }
  return err <= (ext / 4u) + 8u;
}

static void enter_listen(int step)
{
  g_step = step;
  g_phase = PHASE_LISTEN;
  g_baud = (step == TRY_500_OBD) ? 500000u : 250000u;
  g_mode = "PROBE";
  ext_count = 0;
  std_count = 0;
  can_bus_configure(g_baud, 0);
  t_mark = HAL_GetTick();
}

static void lock_j1939(void)
{
  g_phase = PHASE_RUN_J1939;
  g_mode = "J1939";
  memset(gates, 0, sizeof(gates));
  j1939_init(&jctx, on_j1939, 0);
  printf("locked J1939 %lu\r\n", (unsigned long)g_baud);
  fflush(stdout);
}

static void lock_obd(void)
{
  g_phase = PHASE_RUN_OBD;
  g_mode = "OBD";
  obd_isotp_reset(&iso);
  obd_phase = OBD_NEED_00;
  obd_wait = 0;
  obd_idx = 0;
  obd_last_tx = 0;
  obd_dtc_ms = HAL_GetTick();
  map00 = 0;
  map20 = 0;
  map40 = 0;
  memset(pid_seen, 0, sizeof(pid_seen));
  printf("locked OBD %lu\r\n", (unsigned long)g_baud);
  fflush(stdout);
}

static void no_bus(void)
{
  g_phase = PHASE_GAP;
  g_mode = "NONE";
  t_mark = HAL_GetTick();
  printf("no bus\r\n");
  fflush(stdout);
}

static void start_obd_request(void)
{
  can_frame_t frame;

  can_bus_configure(g_baud, 1);
  memset(&frame, 0, sizeof(frame));
  frame.id = 0x7DF;
  frame.dlc = 8;
  obd_build_request(0x01, 1, 0x00, frame.data);
  if (can_bus_send(&frame) != 0) {
    /* A failed transmit still falls through the wait into the next probe. */
  }
  g_phase = PHASE_REQ_WAIT;
  t_mark = HAL_GetTick();
}

static void finish_listen(void)
{
  uint32_t err = can_bus_rx_error_count();
  uint32_t frames = ext_count + std_count;
  int safe = tx_is_safe(frames, err);

  printf("probe %luk ext=%lu std=%lu err=%lu%s\r\n",
         (unsigned long)(g_baud / 1000u),
         (unsigned long)ext_count,
         (unsigned long)std_count,
         (unsigned long)err,
         safe ? "" : " skip tx");
  fflush(stdout);

  if (g_step == TRY_250_J1939 && j1939_bus_ok(ext_count, err)) {
    lock_j1939();
    return;
  }
  if (!safe) {
    if (g_step == TRY_250_J1939 || g_step == TRY_500_OBD) {
      enter_listen(g_step == TRY_250_J1939 ? TRY_500_OBD : TRY_250_OBD);
    } else {
      no_bus();
    }
    return;
  }
  if (g_step == TRY_250_J1939) {
    enter_listen(TRY_500_OBD);
    return;
  }
  start_obd_request();
}

void vehicle_init(void)
{
  printf("DTC-Scanner\r\n");
  printf("FDCAN1 PD0/PD1 probing 250k then 500k\r\n");
  fflush(stdout);
  can_bus_init();
  stat_ms = HAL_GetTick();
  enter_listen(TRY_250_J1939);
}

void vehicle_poll(void)
{
  can_frame_t frame;
  uint32_t now = HAL_GetTick();

  while (can_bus_pop(&frame)) {
    BSP_LED_Toggle(LED_GREEN);
    if (g_phase == PHASE_LISTEN) {
      if (frame.extended) {
        ext_count++;
      } else {
        std_count++;
      }
    } else if (g_phase == PHASE_REQ_WAIT) {
      if (!frame.extended && frame.id >= 0x7E8u && frame.id <= 0x7EFu) {
        lock_obd();
      }
    } else if (g_phase == PHASE_RUN_J1939 && frame.extended) {
      j1939_on_frame(&jctx, frame.id, frame.data, frame.dlc, now);
    } else if (g_phase == PHASE_RUN_OBD) {
      handle_obd_frame(&frame, now);
    }
  }

  if (g_phase == PHASE_LISTEN && (uint32_t)(now - t_mark) >= listen_ms(g_step)) {
    finish_listen();
  } else if (g_phase == PHASE_REQ_WAIT && (uint32_t)(now - t_mark) >= 150u) {
    if (g_step == TRY_500_OBD) {
      enter_listen(TRY_250_OBD);
    } else {
      no_bus();
    }
  } else if (g_phase == PHASE_GAP && (uint32_t)(now - t_mark) >= 1000u) {
    enter_listen(TRY_250_J1939);
  } else if (g_phase == PHASE_RUN_J1939) {
    j1939_tick(&jctx, now);
  } else if (g_phase == PHASE_RUN_OBD) {
    obd_poll(now);
  }

  if ((uint32_t)(now - stat_ms) >= 1000u) {
    stat_ms = now;
    printf("STAT mode=%s baud=%lu rx=%lu drop=%lu err=%lu\r\n",
           g_mode,
           (unsigned long)g_baud,
           (unsigned long)can_bus_rx_count(),
           (unsigned long)can_bus_drop_count(),
           (unsigned long)can_bus_rx_error_count());
    fflush(stdout);
  }
}
