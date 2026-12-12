# HoneyComb V1.5

English | [Русский](README.ru.md)

**888 individually addressable LEDs. Up to 30 FPS in dynamic animations — the V1.5 target. A unified hexagonal structure. A lighting system designed around its own geometry. Local and wireless control (ESP-NOW in V1.5). A sophisticated, logical architecture with safety in mind. Six months of work, a ton of coffee and nights stretching until four in the morning.**

![The actual HoneyComb prototype displaying a rainbow gradient](docs/assets/HoneyComb_Prototype.jpg)

*The actual HoneyComb prototype during Rainbow Wave animation testing.*

## More than a lamp

HoneyComb is my personal student project in embedded engineering: a large-format RGB luminaire through which I explore the interaction between electronics, real-time software and geometric design. I want to build something that is enjoyable to use, interesting to develop and, just as importantly, something I can understand and maintain myself.

The inspiration for HoneyComb came from a hexagonal light I saw on Instagram by [@contrapaul](https://www.instagram.com/contrapaul/). His [original project on Printables](https://www.printables.com/model/1410400-hexagon-led-light-large) was the starting point for my work. Mate, thank you so much for the idea! I initially used his models for 3D printing, but over time developed my own construction based on his concept.

I wanted to take that idea considerably further: instead of a single-colour LED strip, I chose fully individually addressable RGB lighting driven by my own electronics and software with a carefully considered multitasking architecture. A visual idea thus became an engineering project in its own right, with the lamp serving as a platform for experiments with embedded systems.

The physical structure, control PCB, LED map and firmware are parts of a single project. Rather than treating the lighting as a simple sequence of colours, HoneyComb works with the spatial position of every LED. A wave can travel across the entire composition, and a point of light can move through its geometry. The shape itself becomes part of the animation.

## From a working prototype to V1.5

The earliest firmware versions established the visual character of the lamp, and V1.0 became a working reference for further development. V1.5 is effectively the third generation of the project. Each generation inherits the best solutions from its predecessor, gains new approaches and algorithms, and evolves alongside my own knowledge.

V1.5 takes the same hardware platform in a new direction: a carefully designed dual-core ESP-IDF architecture with independent control, rendering, telemetry, protection and diagnostics paths. Its goal is safe, reliable, long-term operation and efficient use of processor and memory resources.

The engineering challenge is not simply to light up 888 LEDs. The system needs to remain responsive and produce smooth visual effects while processing commands, monitoring electrical parameters and managing the resources of a classic ESP32 predictably. V1.5 is designed to replace the original RMT transport with SPI + DMA and separate timing-sensitive rendering from the main control logic.

![HoneyComb V1.5 controller architecture](docs/assets/01_Main_Controller.svg)

## Light, interaction and engineering

The Animation Engine combines spatial effects, procedural motion and time-dependent simulation. The V1.5 target catalogue retains 14 active effects from previous generations and adds five new ones, including a full Fire Simulation.

White Light is intended for everyday lighting: it is the mode expected to spend most of its time above your head, which is, after all, what one might expect from a lamp. Its nominal colour temperature is adjustable from 2700 to 6500 K; it is an RGB model, not a measured value.

But give it a command and the light show begins. Each user effect has its own meaningful adjustable parameter: for some, it is the speed of motion; for others, the intensity of the flames.

The control concept combines a physical rotary encoder on the side of the enclosure, offline voice commands and audible feedback. In V1.5, ESP-NOW extends this to a universal wireless remote and a home server through an ESP32 Gateway, with Home Assistant integration envisaged. Neither the server nor an internet connection is required for local control.

Protection and diagnostics are integral to the project. Current monitoring allows the lamp to tell its user how much power it is consuming, while temperature sensing at the MOSFET thermal contact helps monitor the power stage. The target architecture adds an independent emergency path, session energy estimation and system resource diagnostics. Together, these make system behaviour observable and faults easier to investigate.

## Hardware and software platform

| Parameter | Specification |
|---|---|
| Light source | 888 × WS2815B-V1 RGB, 12 V |
| Geometry | 74 segments of 12 LEDs; approximately 1767 × 884 mm |
| LED strip | 9.25 m, 96 LEDs/m |
| Controller | ESP32-D0WD-V3, two 160 MHz cores, 4 MiB Flash |
| Firmware | C, ESP-IDF 5.5.1, FreeRTOS SMP |
| V1.5 rendering target | Up to 30 FPS for dynamic effects; double-buffered SPI2 + DMA |
| V1.5 target architecture | Seven tasks, bounded IPC resources, explicit resource ownership |

## Project status

The photograph shows the real working prototype running an earlier generation of firmware. This repository is dedicated to V1.5: its architecture has been designed and documented, while subsystem implementation and qualification are ongoing. V1.5 target specifications are not completed test results.

Current technical status and next action: [PROJECT_STATUS](docs/PROJECT_STATUS.md). The working V1.0 remains in its [separate repository](https://github.com/AnyDr/honeycomb_lamp).

## Project documentation

Engineering documentation is maintained in [English](docs/en/) and [Russian](docs/ru/), with shared technical registers and graphics.

| Architecture | |
|---|---|
| [Main Controller](docs/en/01_Main_Controller.md) | [Power Supply & Management](docs/en/02_Power_Supply_and_Management.md) |
| [LED System & Data Transport](docs/en/03_LED_System_and_Data_Transport.md) | [Telemetry & Sensors](docs/en/04_Telemetry_and_Sensors.md) |
| [Safety System](docs/en/05_Safety_System.md) | [Command & State Management](docs/en/06_Command_and_State_Management.md) |
| [Input & Audio Feedback](docs/en/07_Input_and_Audio_Feedback.md) | [Animation Engine](docs/en/08_Animation_Engine.md) |
| [Communication System](docs/en/09_Communication_System.md) | [Hardware documentation](docs/hardware/) |

[Technical registers](docs/registers/) · [Verification Matrix](docs/registers/Verification_Matrix.csv) · [Open Issues](docs/registers/Open_Issues.csv) · [Primary references](docs/references/)

For developers: [workflow and build instructions](AGENTS.md).

---

HoneyComb is an attempt to create something that is both expressive and soundly engineered (without losing my sanity in the process). Light is the visible result; the engineering behind it is the reason this project exists.
