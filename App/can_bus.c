#include "can_bus.h"

#include "fdcan.h"

#include <string.h>

#define CAN_RING_SIZE 64u
#define CAN_RING_MASK (CAN_RING_SIZE - 1u)

static can_frame_t ring[CAN_RING_SIZE];
static volatile uint16_t ring_head;
static volatile uint16_t ring_tail;
static volatile uint32_t drop_count;
static volatile uint32_t rx_count;

static void ring_push(const can_frame_t *frame)
{
  uint16_t head = ring_head;
  uint16_t next = (uint16_t)((head + 1u) & CAN_RING_MASK);

  if (next == ring_tail) {
    drop_count++;
    return;
  }
  ring[head] = *frame;
  __DMB();
  ring_head = next;
  rx_count++;
}

void HAL_FDCAN_RxFifo0Callback(FDCAN_HandleTypeDef *hfdcan, uint32_t RxFifo0ITs)
{
  if ((RxFifo0ITs & FDCAN_IT_RX_FIFO0_MESSAGE_LOST) != 0u) {
    drop_count++;
  }
  if ((RxFifo0ITs & FDCAN_IT_RX_FIFO0_NEW_MESSAGE) == 0u) {
    return;
  }
  while (HAL_FDCAN_GetRxFifoFillLevel(hfdcan, FDCAN_RX_FIFO0) > 0u) {
    FDCAN_RxHeaderTypeDef header;
    uint8_t data[8];
    can_frame_t frame;
    uint32_t dlc;

    if (HAL_FDCAN_GetRxMessage(hfdcan, FDCAN_RX_FIFO0, &header, data) != HAL_OK) {
      break;
    }
    if (header.RxFrameType != FDCAN_DATA_FRAME) {
      continue;
    }
    dlc = header.DataLength;
    if (dlc > 8u) {
      dlc = 8u;
    }
    frame.id = header.Identifier;
    frame.extended = (header.IdType == FDCAN_EXTENDED_ID) ? 1u : 0u;
    frame.dlc = (uint8_t)dlc;
    memset(frame.data, 0, sizeof(frame.data));
    memcpy(frame.data, data, dlc);
    ring_push(&frame);
  }
}

static void install_filters(void)
{
  FDCAN_FilterTypeDef filt;

  memset(&filt, 0, sizeof(filt));
  filt.IdType = FDCAN_STANDARD_ID;
  filt.FilterIndex = 0;
  filt.FilterType = FDCAN_FILTER_MASK;
  filt.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
  filt.FilterID1 = 0;
  filt.FilterID2 = 0;
  if (HAL_FDCAN_ConfigFilter(&hfdcan1, &filt) != HAL_OK) {
    Error_Handler();
  }

  filt.IdType = FDCAN_EXTENDED_ID;
  filt.FilterIndex = 0;
  if (HAL_FDCAN_ConfigFilter(&hfdcan1, &filt) != HAL_OK) {
    Error_Handler();
  }

  if (HAL_FDCAN_ConfigGlobalFilter(&hfdcan1, FDCAN_REJECT, FDCAN_REJECT,
                                   FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE) != HAL_OK) {
    Error_Handler();
  }
}

void can_bus_init(void)
{
  HAL_NVIC_SetPriority(FDCAN1_IT0_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(FDCAN1_IT0_IRQn);
}

void can_bus_configure(uint32_t bitrate, int active)
{
  HAL_NVIC_DisableIRQ(FDCAN1_IT0_IRQn);
  (void)HAL_FDCAN_Stop(&hfdcan1);
  (void)HAL_FDCAN_DeInit(&hfdcan1);

  hfdcan1.Instance = FDCAN1;
  hfdcan1.Init.FrameFormat = FDCAN_FRAME_CLASSIC;
  hfdcan1.Init.Mode = active ? FDCAN_MODE_NORMAL : FDCAN_MODE_BUS_MONITORING;
  hfdcan1.Init.AutoRetransmission = DISABLE;
  hfdcan1.Init.TransmitPause = DISABLE;
  hfdcan1.Init.ProtocolException = DISABLE;
  if (bitrate == 500000u) {
    hfdcan1.Init.NominalPrescaler = 8;
    hfdcan1.Init.NominalSyncJumpWidth = 2;
    hfdcan1.Init.NominalTimeSeg1 = 13;
    hfdcan1.Init.NominalTimeSeg2 = 2;
  } else {
    hfdcan1.Init.NominalPrescaler = 8;
    hfdcan1.Init.NominalSyncJumpWidth = 4;
    hfdcan1.Init.NominalTimeSeg1 = 27;
    hfdcan1.Init.NominalTimeSeg2 = 4;
  }
  hfdcan1.Init.DataPrescaler = 1;
  hfdcan1.Init.DataSyncJumpWidth = 1;
  hfdcan1.Init.DataTimeSeg1 = 1;
  hfdcan1.Init.DataTimeSeg2 = 1;
  hfdcan1.Init.MessageRAMOffset = 0;
  hfdcan1.Init.StdFiltersNbr = 1;
  hfdcan1.Init.ExtFiltersNbr = 1;
  hfdcan1.Init.RxFifo0ElmtsNbr = 32;
  hfdcan1.Init.RxFifo0ElmtSize = FDCAN_DATA_BYTES_8;
  hfdcan1.Init.RxFifo1ElmtsNbr = 0;
  hfdcan1.Init.RxFifo1ElmtSize = FDCAN_DATA_BYTES_8;
  hfdcan1.Init.RxBuffersNbr = 0;
  hfdcan1.Init.RxBufferSize = FDCAN_DATA_BYTES_8;
  hfdcan1.Init.TxEventsNbr = 0;
  hfdcan1.Init.TxBuffersNbr = 0;
  hfdcan1.Init.TxFifoQueueElmtsNbr = 8;
  hfdcan1.Init.TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION;
  hfdcan1.Init.TxElmtSize = FDCAN_DATA_BYTES_8;
  if (HAL_FDCAN_Init(&hfdcan1) != HAL_OK) {
    Error_Handler();
  }
  install_filters();
  if (HAL_FDCAN_Start(&hfdcan1) != HAL_OK) {
    Error_Handler();
  }
  if (HAL_FDCAN_ActivateNotification(&hfdcan1,
                                     FDCAN_IT_RX_FIFO0_NEW_MESSAGE |
                                     FDCAN_IT_RX_FIFO0_MESSAGE_LOST,
                                     0) != HAL_OK) {
    Error_Handler();
  }
  ring_head = 0;
  ring_tail = 0;
  HAL_NVIC_EnableIRQ(FDCAN1_IT0_IRQn);
}

void can_bus_flush(void)
{
  HAL_NVIC_DisableIRQ(FDCAN1_IT0_IRQn);
  ring_tail = ring_head;
  HAL_NVIC_EnableIRQ(FDCAN1_IT0_IRQn);
}

int can_bus_pop(can_frame_t *frame)
{
  uint16_t tail = ring_tail;

  if (tail == ring_head) {
    return 0;
  }
  *frame = ring[tail];
  __DMB();
  ring_tail = (uint16_t)((tail + 1u) & CAN_RING_MASK);
  return 1;
}

int can_bus_send(const can_frame_t *frame)
{
  FDCAN_TxHeaderTypeDef tx;

  if (frame == 0 || frame->dlc > 8u) {
    return -1;
  }
  memset(&tx, 0, sizeof(tx));
  tx.Identifier = frame->id;
  tx.IdType = frame->extended ? FDCAN_EXTENDED_ID : FDCAN_STANDARD_ID;
  tx.TxFrameType = FDCAN_DATA_FRAME;
  tx.DataLength = frame->dlc;
  tx.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
  tx.BitRateSwitch = FDCAN_BRS_OFF;
  tx.FDFormat = FDCAN_CLASSIC_CAN;
  tx.TxEventFifoControl = FDCAN_NO_TX_EVENTS;
  tx.MessageMarker = 0;
  if (HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan1, &tx, frame->data) != HAL_OK) {
    return -1;
  }
  return 0;
}

uint32_t can_bus_rx_error_count(void)
{
  FDCAN_ErrorCountersTypeDef counters;

  if (HAL_FDCAN_GetErrorCounters(&hfdcan1, &counters) != HAL_OK) {
    return 0;
  }
  return counters.RxErrorCnt;
}

uint32_t can_bus_drop_count(void)
{
  return drop_count;
}

uint32_t can_bus_rx_count(void)
{
  return rx_count;
}
