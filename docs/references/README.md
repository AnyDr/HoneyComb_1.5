# Shared technical references

Single location for technical sources used by both language versions. Prefer manufacturer datasheets, official SDK documentation and other primary sources. Record the exact component/document, revision or version, and source URL; identify relevant sections or pages in the referring chapter as needed. Store a local document only when necessary and permitted; otherwise link to the authoritative source. Do not duplicate sources by language or retain obsolete exports without a practical reason.

## LED system references

| Source | Provenance |
|---|---|
| [honeycomb_led_address_map.xlsx](honeycomb_led_address_map.xlsx) | Exact firmware generator input, Git blob 811d81471b3244954d2103a32f8a9bf7685d74b3; source SHA-256 recorded by original generator: 891e3a52a09dd1972f3cb3cac82f167b4da8648454c79fc6c33cf8011fa10d31 |
| [LED_Geometry_V1.0.csv](LED_Geometry_V1.0.csv) | Extracted 888 address/coordinate records, units 0.1 mm, exact table values from led_geometry.c blob bccc56025f6a342311269b09e848589af89d7ccf |
| [Wiring Map](../assets/Honeycomb_Wiring_Patch_5.2.png) | Original Git blob 938fcb37b5e81ab93f28fad4d99018d270394aa9 |
| [Worldsemi WS2815B-V1 datasheet](https://www.gainer-led.com/uploads/42875/files/WS2815B-V1.pdf?rnd=617) | Manufacturer document hosted by distributor, 8 pages; timing p. 3, GRB p. 4; [manufacturer product page](https://www.world-semi.com/ws2815-family/295.html) |
| [TI SN74HCT125](https://www.ti.com/lit/ds/symlink/sn74hct125.pdf) | SCLS069G, Rev. G, October 2022, §§5.2–5.5 |
| [ESP-IDF 5.5.1 SPI Master](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-reference/peripherals/spi_master.html) | SDK API |

V1.0 source commit: [beb333f](https://github.com/AnyDr/honeycomb_lamp/commit/beb333f09c252f18a8eab771542b85a9036ffee6). The workbook used by the generator is retained, not the separate historical documentation workbook. No source code is compiled from this directory. Datasheets are linked rather than duplicated as PDF binaries; relevant limits are recorded in chapter 03.
