#ifndef HC_LED_TRANSPORT_CONFIG_H
#define HC_LED_TRANSPORT_CONFIG_H

#include <limits.h>
#include <stdint.h>
#include "driver/spi_common.h"
#include "board_config.h"
#include "resource_config.h"

/* APPROVED transport selection. These definitions do not initialize SPI or
 * allocate DMA; HC_Render owns initialization and transaction management.
 */
#define HC_LED_SPI_HOST                    SPI2_HOST
#define HC_LED_SPI_MOSI_GPIO               HC_GPIO_LED_MOSI
#define HC_LED_SPI_MISO_GPIO               (-1)
#define HC_LED_SPI_SCLK_GPIO               (-1)
#define HC_LED_SPI_CS_GPIO                 (-1)
#define HC_LED_SPI_MODE                    0U
#define HC_LED_SPI_DEVICE_FLAGS            0U /* SDK default: MSB first. */
#define HC_LED_SPI_ISR_CPU                 ESP_INTR_CPU_AFFINITY_1
#define HC_LED_SPI_DMA_CHANNEL             SPI_DMA_CH_AUTO
#define HC_LED_SPI_TRANSACTION_QUEUE_DEPTH HC_LED_MAX_IN_FLIGHT_TRANSACTIONS

/* PROVISIONAL, electrically UNQUALIFIED WS2815 encoding profile.
 * Verify the actual LED revision, achievable SPI clock, symbols, reset/idle
 * waveform and board electrical behavior in M03 before permitting real TX.
 */
#define HC_LED_SPI_CLOCK_HZ          3200000UL
#define HC_LED_SPI_BITS_PER_DATA_BIT 4U
#define HC_LED_SPI_SYMBOL_ZERO       0x8U /* 1000 */
#define HC_LED_SPI_SYMBOL_ONE        0xCU /* 1100 */
#define HC_LED_RESET_INTERVAL_US     320U
#define HC_LED_TX_TIMEOUT_US         100000LL
_Static_assert(HC_LED_TX_TIMEOUT_US > 0, "TX timeout must be positive");

/* Preserve the physical color mapping of V1.0; 0 is an explicit test option. */
#ifndef HC_LED_SWAP_RG
#define HC_LED_SWAP_RG 1
#endif
_Static_assert(HC_LED_SWAP_RG == 0 || HC_LED_SWAP_RG == 1,
               "HC_LED_SWAP_RG must be 0 or 1");

/* GRB order; sizes are derived, not independent allocation constants.
 * Reset padding rounds upward to whole zero bytes at the configured clock.
 */
#define HC_LED_FRAMEBUFFER_BYTES \
    (HC_LED_PIXEL_COUNT * HC_LED_COLOR_BYTES_PER_PIXEL)
#define HC_LED_ENCODED_DATA_BITS \
    (HC_LED_FRAMEBUFFER_BYTES * CHAR_BIT * HC_LED_SPI_BITS_PER_DATA_BIT)
#define HC_LED_ENCODED_DATA_BYTES (HC_LED_ENCODED_DATA_BITS / CHAR_BIT)
#define HC_LED_RESET_PADDING_BYTES \
    ((UINT64_C(1) * HC_LED_SPI_CLOCK_HZ * HC_LED_RESET_INTERVAL_US + \
      UINT64_C(1000000) * CHAR_BIT - 1U) / (UINT64_C(1000000) * CHAR_BIT))
#define HC_LED_DMA_BUFFER_BYTES \
    (HC_LED_ENCODED_DATA_BYTES + HC_LED_RESET_PADDING_BYTES)
#define HC_LED_DMA_STORAGE_BYTES (HC_LED_DMA_BUFFER_BYTES * HC_LED_DMA_BUFFER_COUNT)
#define HC_LED_SPI_MAX_TRANSFER_BYTES HC_LED_DMA_BUFFER_BYTES

_Static_assert(CHAR_BIT == 8, "LED protocol requires eight-bit bytes");
_Static_assert(HC_LED_SPI_HOST == SPI2_HOST && HC_LED_SPI_MOSI_GPIO == 19,
               "Approved LED SPI mapping changed");
_Static_assert(HC_LED_SPI_MISO_GPIO == -1 && HC_LED_SPI_SCLK_GPIO == -1 &&
               HC_LED_SPI_CS_GPIO == -1, "LED transport must assign only MOSI");
_Static_assert(HC_LED_SPI_MODE == 0U && HC_LED_SPI_DEVICE_FLAGS == 0U,
               "LED SPI must use mode 0, MSB first");
_Static_assert(HC_LED_SPI_ISR_CPU == ESP_INTR_CPU_AFFINITY_1 &&
               HC_LED_SPI_DMA_CHANNEL == SPI_DMA_CH_AUTO,
               "Approved SPI ISR affinity or DMA selection changed");
_Static_assert(HC_LED_SPI_CLOCK_HZ > 0U && HC_LED_RESET_INTERVAL_US > 0U,
               "SPI clock and reset interval must be positive");
_Static_assert(HC_LED_SPI_BITS_PER_DATA_BIT == 4U &&
               HC_LED_SPI_SYMBOL_ZERO == 0x8U && HC_LED_SPI_SYMBOL_ONE == 0xCU,
               "Provisional encoding profile changed; review is required");
_Static_assert(HC_LED_ENCODED_DATA_BITS % CHAR_BIT == 0U,
               "Encoded frame must contain whole bytes");
_Static_assert(HC_LED_FRAMEBUFFER_BYTES == 2664U &&
               HC_LED_ENCODED_DATA_BYTES == 10656U &&
               HC_LED_RESET_PADDING_BYTES == 128U && HC_LED_DMA_BUFFER_BYTES == 10784U,
               "Derived frame sizes differ from the current approved profile");
_Static_assert(HC_LED_DMA_BUFFER_BYTES % 4U == 0U,
               "DMA frame size must remain a multiple of four bytes");
#if HC_LED_DMA_BUFFER_COUNT == 2U
_Static_assert(HC_LED_DMA_STORAGE_BYTES == 21568U, "Double DMA storage mismatch");
#else
_Static_assert(HC_LED_DMA_STORAGE_BYTES == 10784U, "Single DMA storage mismatch");
#endif

#endif
