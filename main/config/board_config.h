#ifndef HC_BOARD_CONFIG_H
#define HC_BOARD_CONFIG_H

#include <stdint.h>
#include "sdkconfig.h"
#include "driver/gpio.h"

#if !defined(CONFIG_IDF_TARGET_ESP32) || !CONFIG_IDF_TARGET_ESP32
#error "HoneyComb V1.5 requires the esp32 target"
#endif

/* APPROVED board mapping. Definitions do not initialize peripherals. */
#define HC_GPIO_LED_MOSI             19
#define HC_GPIO_MOSFET_GATE          18
#define HC_GPIO_LEVEL_SHIFTER_OE     26
#define HC_GPIO_BUZZER               21
#define HC_GPIO_DS18B20_UART2        23
#define HC_GPIO_CURRENT_MONITOR      35  /* ADC1 CH7; input-only, no internal pulls. */
#define HC_GPIO_EC11_A               33
#define HC_GPIO_EC11_B               32
#define HC_GPIO_EC11_SWITCH          25
#define HC_GPIO_VC02_UART1_RX         16
#define HC_GPIO_RESERVED             13

#define HC_LED_PIXEL_COUNT           888U
#define HC_LED_COLOR_BYTES_PER_PIXEL 3U
#define HC_MOSFET_INACTIVE_LEVEL      0U
#define HC_LEVEL_SHIFTER_INACTIVE_LEVEL 1U

#define HC_GPIO_BIT(pin) (UINT64_C(1) << (pin))
#define HC_BOARD_GPIO_MASK ( \
    HC_GPIO_BIT(HC_GPIO_LED_MOSI) | HC_GPIO_BIT(HC_GPIO_MOSFET_GATE) | \
    HC_GPIO_BIT(HC_GPIO_LEVEL_SHIFTER_OE) | HC_GPIO_BIT(HC_GPIO_BUZZER) | \
    HC_GPIO_BIT(HC_GPIO_DS18B20_UART2) | HC_GPIO_BIT(HC_GPIO_CURRENT_MONITOR) | \
    HC_GPIO_BIT(HC_GPIO_EC11_A) | HC_GPIO_BIT(HC_GPIO_EC11_B) | \
    HC_GPIO_BIT(HC_GPIO_EC11_SWITCH) | HC_GPIO_BIT(HC_GPIO_VC02_UART1_RX) | \
    HC_GPIO_BIT(HC_GPIO_RESERVED))
#define HC_BOARD_GPIO_SUM ( \
    HC_GPIO_BIT(HC_GPIO_LED_MOSI) + HC_GPIO_BIT(HC_GPIO_MOSFET_GATE) + \
    HC_GPIO_BIT(HC_GPIO_LEVEL_SHIFTER_OE) + HC_GPIO_BIT(HC_GPIO_BUZZER) + \
    HC_GPIO_BIT(HC_GPIO_DS18B20_UART2) + HC_GPIO_BIT(HC_GPIO_CURRENT_MONITOR) + \
    HC_GPIO_BIT(HC_GPIO_EC11_A) + HC_GPIO_BIT(HC_GPIO_EC11_B) + \
    HC_GPIO_BIT(HC_GPIO_EC11_SWITCH) + HC_GPIO_BIT(HC_GPIO_VC02_UART1_RX) + \
    HC_GPIO_BIT(HC_GPIO_RESERVED))

/* A sum of distinct pin bits equals their OR; duplicate assignments fail. */
_Static_assert(HC_BOARD_GPIO_MASK == HC_BOARD_GPIO_SUM, "GPIO assignments conflict");
_Static_assert((HC_BOARD_GPIO_MASK & ~SOC_GPIO_VALID_GPIO_MASK) == 0,
               "Board mapping contains an invalid ESP32 GPIO");
_Static_assert(((HC_BOARD_GPIO_MASK & ~HC_GPIO_BIT(HC_GPIO_CURRENT_MONITOR)) &
                ~SOC_GPIO_VALID_OUTPUT_GPIO_MASK) == 0,
               "Board mapping uses an input-only GPIO for an output-capable signal");
_Static_assert(HC_GPIO_CURRENT_MONITOR == 35 &&
               !GPIO_IS_VALID_OUTPUT_GPIO(HC_GPIO_CURRENT_MONITOR),
               "Current monitor must remain on input-only GPIO35");
_Static_assert(HC_LED_PIXEL_COUNT == 888U && HC_LED_COLOR_BYTES_PER_PIXEL == 3U,
               "Approved LED geometry changed");
_Static_assert(HC_MOSFET_INACTIVE_LEVEL == 0U &&
               HC_LEVEL_SHIFTER_INACTIVE_LEVEL == 1U,
               "Inactive GPIO commands must remain Gate LOW and /OE HIGH");

/* Commanded levels do not establish electrical safety during reset/ROM/boot. */
#endif
