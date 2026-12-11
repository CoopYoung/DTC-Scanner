# DTC-Scanner

CAN ingest for a NUCLEO-H753ZI (STM32H753). The firmware listens on FDCAN1, locks onto SAE J1939 or ISO 15765 OBD-II, and prints the decoded values on the ST-Link virtual COM port.

The log is USART3 (PD8/PD9) at 115200 8N1. Open the ST-Link USB serial port. K-line and J1850 are not supported.

## Wiring

The Nucleo has no CAN transceiver. Connect a 3.3 V transceiver (TJA1051/3 or equivalent) like this:

| Signal | Nucleo | Transceiver | OBD-II |
| --- | --- | --- | --- |
| RX | PD0 (FDCAN1_RX) | RXD | |
| TX | PD1 (FDCAN1_TX) | TXD | |
| CAN-H | | CANH | pin 6 |
| CAN-L | | CANL | pin 14 |
| Ground | GND | GND | pin 4 or 5 |

Hold the transceiver in active (high-speed) mode. Do not connect OBD pin 16 (battery) to the Nucleo.

## What it does

1. Listens silently at 250 kbit/s for about 750 ms.
2. Extended frames with a quiet error counter lock J1939. Broadcast PGNs are decoded in place. BAM multi-packet messages, including DM1, are reassembled. Directed RTS/CTS is reported and left alone.
3. Otherwise it listens at 500 kbit/s, then transmits one functional OBD request (`7DF`, mode 01 PID 00) only when that listen does not show a busy bus at the wrong bitrate. No response falls back to the same request at 250 kbit/s.
4. OBD mode reads the supported-PID bitmaps, then polls RPM, speed, coolant, intake temperature, load, throttle, MAP, MAF, fuel level, and module voltage, plus service 03 DTCs.

A 1 Hz status line looks like `STAT mode=J1939 baud=250000 rx=1204 drop=0 err=0`. Known J1939 slots use J1939-71 scaling. All-ones is `n/a` and the error indicator is `error`. Unknown PGNs are printed as raw bytes. Repeat broadcasts are limited to about 2 Hz unless the payload changes. DM1 is printed on every copy.

## Build

The tree vendors the STM32CubeH7 V1.12.1 HAL, CMSIS, Nucleo BSP, and USB device library commits pinned by that package. `arm-none-eabi-gcc` is required.

```sh
make
make test
```

`make` writes `build/dtc-scanner.elf`. `make test` runs the host decoder checks (PGN/SPN, BAM, DM1, OBD scaling, ISO-TP). Flash the ELF with STM32CubeProgrammer or OpenOCD. This repository build does not talk to a vehicle.
