#include "j1939.h"
#include "obd.h"

#include <stdio.h>
#include <string.h>

static int g_fail;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                 \
      g_fail++;                                                              \
    }                                                                        \
  } while (0)

static j1939_evt_t g_evt;
static int g_evt_count;
static uint8_t g_evt_data[J1939_BAM_MAX_BYTES];

static void on_evt(const j1939_evt_t *evt, void *user)
{
  (void)user;
  g_evt = *evt;
  if (evt->data != 0 && evt->len > 0u && evt->len <= sizeof g_evt_data) {
    memcpy(g_evt_data, evt->data, evt->len);
    g_evt.data = g_evt_data;
  }
  g_evt_count++;
}

static void test_ids(void)
{
  j1939_id_t id;

  j1939_decode_id(0x0CF00400u, &id);
  CHECK(id.priority == 3);
  CHECK(id.pf == 0xF0);
  CHECK(id.ps == 0x04);
  CHECK(id.sa == 0x00);
  CHECK(id.pgn == 0xF004u);

  j1939_decode_id((6u << 26) | (0xEAu << 16) | (0xFFu << 8) | 0xF9u, &id);
  CHECK(id.priority == 6);
  CHECK(id.pf == 0xEA);
  CHECK(id.ps == 0xFF);
  CHECK(id.sa == 0xF9);
  CHECK(id.pgn == 0xEA00u);
}

static void test_eec1_and_et1(void)
{
  const uint8_t eec1[8] = {0x00, 0xFF, 0xAA, 0x91, 0x39, 0x00, 0x00, 0x00};
  const uint8_t et1[8] = {0x78, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
  j1939_spn_value_t spn[4];
  int n;
  int i;
  int saw_speed = 0;
  int saw_demand = 0;
  int saw_actual = 0;

  n = j1939_decode_spns(61444u, eec1, 8, spn, 4);
  CHECK(n == 3);
  for (i = 0; i < n; i++) {
    if (spn[i].spn == 190) {
      saw_speed = 1;
      CHECK(spn[i].status == J1939_VALUE_OK);
      CHECK(spn[i].micro == 1842125000LL);
    } else if (spn[i].spn == 512) {
      saw_demand = 1;
      CHECK(spn[i].status == J1939_VALUE_NA);
    } else if (spn[i].spn == 513) {
      saw_actual = 1;
      CHECK(spn[i].status == J1939_VALUE_OK);
      CHECK(spn[i].micro == 45000000LL);
    }
  }
  CHECK(saw_speed && saw_demand && saw_actual);
  CHECK(strcmp(j1939_pgn_name(61444u), "EEC1") == 0);

  n = j1939_decode_spns(65262u, et1, 8, spn, 4);
  CHECK(n == 2);
  CHECK(spn[0].spn == 110);
  CHECK(spn[0].status == J1939_VALUE_OK);
  CHECK(spn[0].micro == 80000000LL);
  CHECK(spn[1].spn == 175);
  CHECK(spn[1].status == J1939_VALUE_NA);
}

static void test_bam_dm1(void)
{
  static j1939_ctx_t ctx;
  const uint8_t cm[8] = {32, 10, 0, 2, 0xFF, 0xCA, 0xFE, 0x00};
  const uint8_t dt1[8] = {1, 0x04, 0xFF, 0x6E, 0x00, 0x03, 0x01, 0xCD};
  const uint8_t dt2[8] = {2, 0xAB, 0x81, 0x05, 0xFF, 0xFF, 0xFF, 0xFF};
  const uint8_t expect[10] = {0x04, 0xFF, 0x6E, 0x00, 0x03, 0x01, 0xCD, 0xAB, 0x81, 0x05};
  j1939_dm1_t dm1;

  g_evt_count = 0;
  j1939_init(&ctx, on_evt, 0);
  j1939_on_frame(&ctx, 0x1CECFF00u, cm, 8, 1000);
  CHECK(g_evt_count == 0);
  j1939_tick(&ctx, 1749);
  CHECK(g_evt_count == 0);
  j1939_on_frame(&ctx, 0x1CEBFF00u, dt1, 8, 1100);
  CHECK(g_evt_count == 0);
  j1939_on_frame(&ctx, 0x1CEBFF00u, dt2, 8, 1200);
  CHECK(g_evt_count == 1);
  CHECK(g_evt.kind == J1939_EVT_MSG);
  CHECK(g_evt.pgn == J1939_PGN_DM1);
  CHECK(g_evt.sa == 0x00);
  CHECK(g_evt.len == 10);
  CHECK(memcmp(g_evt.data, expect, 10) == 0);

  CHECK(j1939_decode_dm1(g_evt.data, g_evt.len, &dm1) == 0);
  CHECK(dm1.mil == 0);
  CHECK(dm1.red == 0);
  CHECK(dm1.amber == 1);
  CHECK(dm1.protect == 0);
  CHECK(dm1.dtc_count == 2);
  CHECK(dm1.dtc[0].spn == 110u);
  CHECK(dm1.dtc[0].fmi == 3);
  CHECK(dm1.dtc[0].oc == 1);
  CHECK(dm1.dtc[1].spn == 0x4ABCDu);
  CHECK(dm1.dtc[1].fmi == 1);
  CHECK(dm1.dtc[1].oc == 5);
}

static void test_bam_timeout_and_rts(void)
{
  static j1939_ctx_t ctx;
  const uint8_t cm[8] = {32, 10, 0, 2, 0xFF, 0xCA, 0xFE, 0x00};
  const uint8_t late[8] = {1, 0x04, 0xFF, 0x6E, 0x00, 0x03, 0x01, 0xCD};
  const uint8_t rts[8] = {16, 10, 0, 2, 0xFF, 0xCA, 0xFE, 0x00};

  g_evt_count = 0;
  j1939_init(&ctx, on_evt, 0);
  j1939_on_frame(&ctx, 0x1CECFF00u, cm, 8, 5000);
  j1939_tick(&ctx, 5749);
  CHECK(g_evt_count == 0);
  j1939_tick(&ctx, 5750);
  CHECK(g_evt_count == 1);
  CHECK(g_evt.kind == J1939_EVT_BAM_TIMEOUT);
  CHECK(g_evt.pgn == J1939_PGN_DM1);
  j1939_on_frame(&ctx, 0x1CEBFF00u, late, 8, 5800);
  CHECK(g_evt_count == 1);

  j1939_on_frame(&ctx, (7u << 26) | (0xECu << 16) | (0x80u << 8) | 0x01u, rts, 8, 6000);
  CHECK(g_evt_count == 2);
  CHECK(g_evt.kind == J1939_EVT_RTS_SKIPPED);
  CHECK(g_evt.dest == 0x80);
  CHECK(g_evt.sa == 0x01);
  CHECK(g_evt.pgn == J1939_PGN_DM1);
}

static void test_obd_scaling(void)
{
  const uint8_t rpm[4] = {0x41, 0x0C, 0x0C, 0xE4};
  const uint8_t coolant[3] = {0x41, 0x05, 0x78};
  obd_pid_t value;
  char dtc[6];
  uint32_t bitmap = (1u << 31) | (1u << 20) | 1u;

  CHECK(obd_decode_pid(rpm, 4, &value) == 1);
  CHECK(value.pid == 0x0C);
  CHECK(value.micro == 825000000LL);
  CHECK(strcmp(value.name, "Engine RPM") == 0);

  CHECK(obd_decode_pid(coolant, 3, &value) == 1);
  CHECK(value.micro == 80000000LL);

  CHECK(obd_bitmap_has(bitmap, 0x01, 0x01) == 1);
  CHECK(obd_bitmap_has(bitmap, 0x0C, 0x01) == 1);
  CHECK(obd_bitmap_has(bitmap, 0x0D, 0x01) == 0);
  CHECK(obd_bitmap_has(bitmap, 0x20, 0x01) == 1);

  obd_format_dtc(0x0301, dtc);
  CHECK(strcmp(dtc, "P0301") == 0);
  obd_format_dtc(0x4455, dtc);
  CHECK(strcmp(dtc, "C0455") == 0);
}

static void test_isotp_dtcs(void)
{
  obd_isotp_rx_t rx;
  obd_isotp_out_t out;
  const uint8_t ff[8] = {0x10, 0x09, 0x43, 0x03, 0x01, 0x03, 0x02, 0x04};
  const uint8_t cf[8] = {0x21, 0x00, 0x04, 0x22, 0x00, 0x00, 0x00, 0x00};
  const uint8_t expect[9] = {0x43, 0x03, 0x01, 0x03, 0x02, 0x04, 0x00, 0x04, 0x22};
  uint16_t codes[4];
  int n;
  char text[6];

  obd_isotp_reset(&rx);
  obd_isotp_feed(&rx, 0x7E8, ff, &out);
  CHECK(out.complete == 0);
  CHECK(out.send_fc == 1);
  CHECK(out.fc_id == 0x7E0);
  CHECK(out.fc[0] == 0x30);
  CHECK(out.fc[1] == 0x00);
  CHECK(out.fc[2] == 0x00);

  obd_isotp_feed(&rx, 0x7E8, cf, &out);
  CHECK(out.complete == 1);
  CHECK(out.len == 9);
  CHECK(memcmp(out.data, expect, 9) == 0);

  n = obd_dtc_list(out.data, out.len, codes, 4);
  CHECK(n == 4);
  CHECK(codes[0] == 0x0301);
  CHECK(codes[1] == 0x0302);
  CHECK(codes[2] == 0x0400);
  CHECK(codes[3] == 0x0422);
  obd_format_dtc(codes[0], text);
  CHECK(strcmp(text, "P0301") == 0);
  obd_format_dtc(codes[3], text);
  CHECK(strcmp(text, "P0422") == 0);
}

int main(void)
{
  test_ids();
  test_eec1_and_et1();
  test_bam_dm1();
  test_bam_timeout_and_rts();
  test_obd_scaling();
  test_isotp_dtcs();
  if (g_fail != 0) {
    printf("%d check(s) failed\n", g_fail);
    return 1;
  }
  printf("all decode checks passed\n");
  return 0;
}
