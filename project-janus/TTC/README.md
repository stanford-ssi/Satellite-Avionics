# Yapling TT&C board

Yapling is the telemetry, tracking and command board for the next SSI satellite. It carries the UHF housekeeping radio, the S-band downlink and the processors that run them.

The full design write-up is in the [board overview](https://docs.google.com/document/d/1SFLlZSrYIdTYoNENIDAK5zWQtVW7P5BA0ctqJHSX7u0/edit?usp=sharing).

## Status

The schematics are tentatively done. The PCB is only an area study.

## What is on the board

| Block | Main parts | Job |
|---|---|---|
| Power | LTC3633A dual buck, TPS22965 load switch | 2S battery in, 3.3 V logic rail, 4.9 V radio rail, switched PA rail |
| Housekeeping | RP2350B, MR25H40 MRAM, TMP100, TPS3435 watchdog | Runs the UHF link, controls the downlink processor, talks on CAN |
| UHF radio | NiceRF 1262MiniF27 (SX1262, 433 MHz) | Beacon, telemetry and commands, up to about 29 dBm |
| S-band downlink | ESP32-S3-PICO-1, GRF5526 PA, LFCN-2500+ filter | High-rate downlink near 2.4 GHz |
| Payload Ethernet | CH390D, HX1188NLT magnetics | 10/100 Ethernet to the payload through the backplane |
| CAN | SN65HVD233 | Bus to the rest of the spacecraft |
| Service ports | Two USB-C, USBLC6 ESD, TPS3700 | Programming and debug for each processor |

## Connections

| Connector | What it carries |
|---|---|
| J501, backplane | Battery input, CAN, payload Ethernet |
| J601, SMA | UHF antenna |
| J401, SMA | S-band antenna |
| J100, USB-C | RP2350B programming |
| J200, USB-C | ESP32-S3 programming |

Each processor has its own watchdog. Bridge JP100 (RP2350B) or JP200 (ESP32-S3) to disable it while flashing over USB.

## Files

| Path | Contents |
|---|---|
| `schematics/Yapling.kicad_sch` | Top sheet. Open `Yapling.kicad_pro` in KiCad 10. |
| `calcs/input_filter.py` | Input filter impedance model |
| `calcs/sband_filter.py` | Harmonic filter response from Mini-Circuits data |
| `Yapling Design Master.xlsx` | Dual buck design calculations |

The symbol and footprint libraries are in `component_library/kicad-libraries/SSI_ICs/`.

## Firmware notes

These are hardware behaviours the firmware has to respect.

- The RP2350B should pulse `ESP_RST_N` after it boots so the ESP32-S3 starts on settled rails.
- To reflash the ESP32-S3 from the RP2350B, hold `ESP_BOOT` and `ESP_WD_EN` low, reset it, then use UART0.
- The boot MRAM runs at 40 MHz at most and has no erase command. Set the QSPI clock divider to match.

## Open items

- Rail voltage, PA current and PA temperature are not measured yet. The RP2350B has six free ADC pins for this.
- The ESP32-S3-PICO-1-N8R8 is rated to 65 °C ambient, or 85 °C with PSRAM ECC on. Check this against the thermal model with the PA running.
- The T1S backplane PHY is still to be chosen.
- The S-band channel needs frequency coordination.
