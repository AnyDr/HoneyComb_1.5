#ifndef HC_TASK_ENTRIES_H
#define HC_TASK_ENTRIES_H

#include "freertos/FreeRTOS.h"

void hc_task_safety_entry(void *parameters);
void hc_task_control_entry(void *parameters);
void hc_task_telemetry_entry(void *parameters);
void hc_task_input_entry(void *parameters);
void hc_task_monitor_entry(void *parameters);
void hc_task_render_entry(void *parameters);
void hc_task_communication_entry(void *parameters);

#endif
