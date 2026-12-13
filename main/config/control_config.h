#ifndef HC_CONTROL_CONFIG_H
#define HC_CONTROL_CONFIG_H

#include <stdint.h>

/* Initial owner-approved budgets; adjust against measured service latency. */
#define HC_COMMAND_TTL_US INT64_C(1000000)
#define HC_CONTROL_BATCH_COMMANDS 4U
#define HC_CONTROL_BATCH_BUDGET_US INT64_C(1000)
#define HC_CONTROL_SERVICE_INTERVAL_MS 50U

/* RAM-only defaults; independent parameter values follow the immutable registry. */
#define HC_CONTROL_DEFAULT_BRIGHTNESS 38U
#define HC_CONTROL_DEFAULT_ANIMATION_ID 0x0001U
#define HC_CONTROL_DEFAULT_CCT_K 4000
#define HC_BRIGHTNESS_GRID_STEPS 34U

_Static_assert(HC_COMMAND_TTL_US > 0 && HC_CONTROL_BATCH_COMMANDS > 0 &&
    HC_CONTROL_BATCH_BUDGET_US > 0 && HC_CONTROL_SERVICE_INTERVAL_MS > 0,
    "Invalid Control service budgets");
_Static_assert(HC_CONTROL_DEFAULT_BRIGHTNESS <= UINT8_MAX &&
    HC_CONTROL_DEFAULT_ANIMATION_ID == 0x0001U &&
    HC_CONTROL_DEFAULT_CCT_K >= 2700 && HC_CONTROL_DEFAULT_CCT_K <= 6500 &&
    (HC_CONTROL_DEFAULT_CCT_K - 2700) % 100 == 0, "Invalid boot defaults");

#endif
