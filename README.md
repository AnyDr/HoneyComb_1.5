# HoneyComb V1.5

English | [Русский](README.ru.md)

Independent ESP-IDF project for the HoneyComb lamp. The current implementation milestone is M02.D: task/IPC foundation and System Monitor. The functional lamp subsystems have not yet been implemented.

Platform: ESP32-D0WD-V3 rev. 3.1, 888 WS2815 LEDs; C, ESP-IDF **5.5.1**, Windows / VS Code with the ESP-IDF extension. CPU 160 MHz, standard dual-core ESP-IDF SMP, tick 100 Hz, 4 MiB Flash in DIO mode at 40 MHz, PSRAM disabled, UART0/Monitor 115200 baud. Internal project name: `honeycomb_lamp_v15`; version: `1.5.0`.

Design decisions: [M00/M01 architecture](docs/HoneyComb_V1.5_Architecture_M00_M01.md). [Project status and open issues](docs/PROJECT_STATUS.md). M00 is closed for design; M01 is approved at design level. Individual subsystems are implemented and qualified in stages. V1.0 is not migrated wholesale or modified.

## Architecture documentation

[English chapters](docs/en/README.md) · [Русские главы](docs/ru/README.md) · [Shared registers](docs/registers/) · [Graphics](docs/assets/) · [References](docs/references/) · [Hardware design files](docs/hardware/)

The architecture review is in progress; further implementation is paused until all chapters and the cross-document audit are complete. Approved chapters supersede duplicate M00/M01 requirements; remaining requirements, baseline and implementation evidence are retained until the full audit. M02.D: source implementation present and host mock checks PASS; operator ESP-IDF Build and hardware qualification are not confirmed.

## Directories

The table describes module responsibilities; unimplemented directories are not kept empty. `verification/` appears when tests or verification evidence exist.

| Path | Responsibility |
|---|---|
| `main/config` | Centralized compile-time configuration |
| `main/core` | Tasks, state contracts, queues, snapshots, synchronization |
| `main/control` | Commands, application state, UI, Power Manager |
| `main/safety` | Protective decisions, emergency state and emergency handling |
| `main/telemetry` | Current/temperature measurements and their status |
| `main/render` | Render orchestration and framebuffer |
| `main/animations` | Effects and their registry |
| `main/transport` | SPI DMA LED transport and protocol encoding |
| `main/input` | Local events and command generation |
| `main/hw` | Physical drivers and board operations |
| `main/communication` | ESP-NOW and application protocol |
| `main/diagnostics` | System Monitor and diagnostics |
| `verification` | Future host tests and verification resources |
| `docs` | Approved architecture and project status |

Initially, a single `main` component is used. Configuration headers are included in `main.c`, so their compile-time checks participate in subsequent builds. The `esp_driver_spi` dependency provides SDK configuration constants; it does not imply SPI initialization.

## Boundaries and safety

`app_main()` preloads Gate=LOW and /OE=HIGH, configures the corresponding outputs independently and repeats both inactive commands. All return values are checked; a failure does not produce a claim of successful initialization of the affected GPIO or of a safe electrical state. These are software commands, not measured levels. LED activation is prohibited in every branch; GPIO19 is not initialized as LED transport. After successful GPIO/general initialization, the application starts the M02.D task foundation and returns from `app_main()`.

Control, Safety, Telemetry, Render/SPI DMA, Input and ESP-NOW are not implemented. System Monitor is implemented to collect and publish actual system statistics. Infrastructure queues and snapshots exist; DMA buffers, sensor drivers, signal generation, LED activation and SYSTEM_READY do not. Startup and IPC contracts are described in PROJECT_STATUS.md. The watchdog/Kconfig baseline does not qualify future tasks or their timeouts. SPI/WS2815 timing is **PROVISIONAL** and has not been electrically verified; buffer sizes are calculated and memory is not allocated. Monitor logging=1 is the development setting; the operational configuration uses logging=0 while retaining collection and publication of diagnostics. Settings are in `main/config/system_monitor_config.h`. MONITOR_ENABLED=0 disables collection. The first CPU sample is N/A; methodology and limitations are documented in PROJECT_STATUS.md.

Software cannot guarantee Gate, /OE or DATA states during reset, ROM, bootloader, brownout or panic. Known backfeeding remains an open hardware issue. Hardware tests require separate approval and compliance with the architectural prerequisites.

## Standard build

1. Open the existing `HoneyComb_v1.5` folder in VS Code. Agents must not rename it; absolute paths are not used in source files.
2. Select the installed SDK **5.5.1** and its tools in the ESP-IDF extension. The project target is `esp32`, specified in `sdkconfig.defaults`.
3. After applying a ZIP patch, run **ESP-IDF: Full Clean Project**, followed by the standard **ESP-IDF: Build your project** command. The SDK generates `sdkconfig`, the `build` directory and the partition table. No special scripts are required.
4. Check the effective `sdkconfig`: 160 MHz, two cores using the standard IDF kernel, 100 Hz, Flash 4 MiB/DIO/40 MHz, PSRAM off, UART0/Monitor 115200, watchdogs, stack canary, runtime stats/trace with U64 and ESP_TIMER, ELF Core Dump to Flash and panic print/reboot. Baud and dependent settings use standard SDK-derived values.
5. Check the generated partition table and binary bounds; record results in `docs/PROJECT_STATUS.md`. A successful build alone does not demonstrate electrical safety or qualification of the entire architecture.

Flash / Erase are not currently authorized. For a separately approved hardware stage, use the standard ESP-IDF extension Flash / Monitor actions after satisfying backup and output-isolation prerequisites from the architecture. Do not record the COM port in the project.

## Configuration and artifacts

`sdkconfig.defaults` is tracked in Git as a reproducible baseline; generated root-level `sdkconfig` and `sdkconfig.old` are ignored. For each qualified build, separately retain its effective `sdkconfig`, defaults, partition CSV/generated table, matching ELF/BIN/MAP, SDK version, source files and Git commit if available. Such approved sets may be stored under `verification/qualified/`; root artifact ignore rules do not apply to them. No qualified artifact set has been created yet.
