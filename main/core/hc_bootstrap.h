#ifndef HC_BOOTSTRAP_H
#define HC_BOOTSTRAP_H

#include <stdbool.h>

#include "hc_types.h"

bool hc_bootstrap_start(bool gpio_inactive_commands_ok);
bool hc_bootstrap_acknowledge_task(hc_task_id_t id);
bool hc_bootstrap_wait_terminal(bool *release_received);
bool hc_bootstrap_wait_prepare(hc_task_id_t id);
bool hc_bootstrap_mark_prepared(hc_task_id_t id);
bool hc_bootstrap_wait_task_release(hc_task_id_t id);
bool hc_bootstrap_mark_operation(hc_task_id_t id);

#endif
