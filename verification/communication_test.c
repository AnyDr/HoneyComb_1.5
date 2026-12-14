/* M08.B.4 actual bootstrap/registry/owner source with deterministic SDK
 * and transport doubles. No real RTOS scheduling, credentials or RF. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hc_bootstrap.h"
#include "hc_tasks.h"
#include "hc_task_entries.h"
#include "hc_communication.h"
#include "hc_provisioning.h"

/* The existing service fixture exercises direct owner initialization. The
 * actual provisioning decoder/loader has its own focused native fixture. */
esp_err_t hc_provisioning_load(hc_provisioning_t *out)
{ assert(out); memset(out, 0, sizeof(*out)); return ESP_ERR_NOT_FOUND; }
void hc_provisioning_clear(hc_provisioning_t *out)
{ if (out) memset(out, 0, sizeof(*out)); }
void hc_provisioning_clear_radio_keys(hc_provisioning_t *out)
{ assert(out); }
esp_err_t hc_provisioning_read_mac(uint8_t mac[HC_ESPNOW_MAC_SIZE])
{ assert(mac); return ESP_ERR_NOT_FOUND; }
#include "hc_enp_session.h"
bool hc_enp_session_init(hc_enp_session_t *s) { (void)s; return false; }
void hc_enp_session_deinit(hc_enp_session_t *s) { assert(s); memset(s,0,sizeof(*s)); }
hc_enp_rx_result_t hc_enp_session_receive(hc_enp_session_t *s,
    const hc_provisioning_t *c, const hc_catalogue_t *catalogue,
    const hc_espnow_rx_t *r, uint64_t now,
    uint8_t *p, size_t cap, size_t *n, hc_enp_ingress_t *ingress)
{ (void)s; (void)c; (void)catalogue; (void)r; (void)now; (void)p; (void)cap;
  (void)ingress; *n=0; return HC_ENP_RX_IGNORED; }
bool hc_enp_session_current(const hc_enp_peer_session_t *p, uint64_t now)
{ (void)p; (void)now; return false; }
hc_enp_availability_t hc_enp_session_availability(const hc_enp_peer_session_t *p, uint64_t now)
{ (void)p; (void)now; return HC_PEER_UNKNOWN; }
hc_enp_rx_result_t hc_enp_session_heartbeat(hc_enp_session_t *s, const hc_provisioning_t *c,
    const hc_enp_ingress_t *i, uint64_t now, uint8_t *p, size_t cap, size_t *n)
{ (void)s; (void)c; (void)i; (void)now; (void)p; (void)cap; *n=0; return HC_ENP_RX_IGNORED; }
hc_enp_rx_result_t hc_enp_session_finalize(hc_enp_session_t *s,const hc_provisioning_t *c,
    unsigned i,uint64_t now,uint8_t *p,size_t cap,size_t *n)
{ (void)s; (void)c; (void)i; (void)now; (void)p; (void)cap; *n=0; return HC_ENP_RX_IGNORED; }
#include "hc_enp_push.h"
hc_enp_rx_result_t hc_enp_push_prepare(hc_enp_session_t *s,const hc_provisioning_t *c,
    uint64_t now,hc_tx_priority_t limit,unsigned *selected,uint8_t *p,size_t cap,size_t *n)
{ (void)s; (void)c; (void)now; (void)limit; (void)selected; (void)p; (void)cap; *n=0; return HC_ENP_RX_IGNORED; }
#include "hc_enp_read.h"
hc_enp_rx_result_t hc_enp_read_request(hc_enp_session_t *s, const hc_provisioning_t *c,
    const hc_catalogue_t *catalogue, const hc_enp_ingress_t *i, uint64_t now,
    uint8_t *p, size_t cap, size_t *n)
{ (void)s; (void)c; (void)catalogue; (void)i; (void)now; (void)p; (void)cap; *n=0; return HC_ENP_RX_IGNORED; }
#include "hc_enp_command.h"
hc_enp_rx_result_t hc_enp_command_request(hc_enp_receipts_t *l,hc_enp_session_t *s,
    const hc_provisioning_t *c,const hc_enp_ingress_t *i,uint64_t now,
    uint8_t *p,size_t cap,size_t *n)
{ (void)l; (void)s; (void)c; (void)i; (void)now; (void)p; (void)cap; *n=0; return HC_ENP_RX_IGNORED; }
#include "esp_app_desc.h"
const esp_app_desc_t *esp_app_get_description(void)
{ static const esp_app_desc_t app={.version="fixture"}; return &app; }
bool hc_catalogue_init(hc_catalogue_t *c, const hc_catalogue_identity_t *i)
{ (void)c; (void)i; return false; }
#include "communication_config.h"
#include "system_monitor_config.h"
#include "freertos/event_groups.h"
#include "esp_task_wdt.h"

static int tokens[HC_TASK_COUNT], group, lock_depth;
static hc_task_id_t owner = HC_TASK_CONTROL;
static int64_t now = 1000000;
static EventBits_t bits;
static bool created[HC_TASK_COUNT], registered[HC_TASK_COUNT];
static int fail_create = -1, fail_ack = -1, fail_prepare = -1;
static bool render_fault, publication_failure;
static unsigned adds, feeds, created_count;
static unsigned start_calls, service_calls, send_calls, stop_calls, rx_left;
static bool fail_start, pending, completion, timeout_next;
static bool prepare_service;
static unsigned service_scenario;
static unsigned stop_busy;
static esp_err_t send_error;
static hc_espnow_diagnostics_t radio;
static hc_espnow_completion_t last;
static uint8_t sent[32], mac[6] = {2,0,0,0,0,2};

int64_t esp_timer_get_time(void) { assert(!lock_depth); return now; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { assert(!lock_depth); return &tokens[owner]; }
void mock_enter(portMUX_TYPE *l) { assert(!*l && !lock_depth); *l = 1; ++lock_depth; }
void mock_exit(portMUX_TYPE *l) { assert(*l && lock_depth == 1); *l = 0; --lock_depth; }
void mock_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t b, eNotifyAction action)
{ assert(task && index == 0 && b && action == eSetBits && !lock_depth); return pdTRUE; }
void vTaskSuspend(TaskHandle_t task) { (void)task; abort(); }
void vTaskDelay(TickType_t ticks) { (void)ticks; abort(); }
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) { (void)clear; (void)wait; abort(); }
esp_err_t esp_task_wdt_add(TaskHandle_t task)
{ assert(!task && !lock_depth && !registered[owner]); registered[owner] = true; ++adds; return ESP_OK; }
esp_err_t esp_task_wdt_status(TaskHandle_t task)
{ assert(!task); return registered[owner] ? ESP_OK : ESP_ERR_NOT_FOUND; }
esp_err_t esp_task_wdt_reset(void)
{ assert(!lock_depth && registered[owner]); ++feeds; return ESP_OK; }

bool hc_commands_init(void) { return true; }
bool hc_snapshots_init(void) { return true; }
bool hc_emergency_init(void) { return true; }
bool hc_snapshots_publish_system(const hc_system_snapshot_t *s)
{ assert(s && !s->led_activation_allowed); return !publication_failure; }
void hc_system_monitor_init_memory_before(void) {}
void hc_system_monitor_init_memory_after(hc_system_snapshot_t *s) { assert(s); }

void hc_task_safety_entry(void *p) { (void)p; abort(); }
void hc_task_control_entry(void *p) { (void)p; abort(); }
void hc_task_telemetry_entry(void *p) { (void)p; abort(); }
void hc_task_input_entry(void *p) { (void)p; abort(); }
void hc_task_monitor_entry(void *p) { (void)p; abort(); }
void hc_task_render_entry(void *p) { (void)p; abort(); }

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t entry, const char *name, uint32_t stack,
                                  void *param, UBaseType_t priority, TaskHandle_t *out, BaseType_t core)
{
    const TaskFunction_t functions[] = {hc_task_safety_entry, hc_task_control_entry,
        hc_task_telemetry_entry, hc_task_input_entry, hc_task_monitor_entry,
        hc_task_render_entry, hc_task_communication_entry};
    assert(!param && out && !lock_depth);
    for (unsigned i = 0; i < HC_TASK_COUNT; ++i) if (entry == functions[i]) {
        const hc_task_config_t *c = hc_tasks_get_config((hc_task_id_t)i);
        assert(c && !strcmp(name,c->name) && stack == c->stack_bytes &&
               priority == c->priority && core == (BaseType_t)c->core);
        if ((int)i == fail_create) { *out = NULL; return pdFALSE; }
        assert(!created[i]); created[i] = true; ++created_count; *out = &tokens[i];
        return pdPASS;
    }
    abort();
}
EventGroupHandle_t xEventGroupCreate(void) { assert(!bits); return &group; }
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t value)
{ assert(g == &group && !(value & 0xff000000U)); bits |= value; return bits; }

EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t mask, BaseType_t clear,
                               BaseType_t all, TickType_t wait)
{
    assert(g == &group && !clear && mask && !(mask & 0xff000000U));
    if (all) {
        const bool ack = wait == 100;
        assert(ack || wait == 500);
        for (unsigned i = 0; i < HC_TASK_COUNT; ++i) {
            unsigned bit = 1U << (i + (ack ? 0U : 7U));
            if (!(mask & bit)) continue;
            assert(created[i]);
            if (ack) {
                if ((int)i == fail_ack) continue;
                assert(hc_tasks_mark_entry_started((hc_task_id_t)i));
                assert(hc_bootstrap_acknowledge_task((hc_task_id_t)i));
            } else {
                if ((int)i == fail_prepare || (render_fault && i == HC_TASK_RENDER)) continue;
                assert(hc_bootstrap_wait_prepare((hc_task_id_t)i));
                if (prepare_service && i == HC_TASK_COMMUNICATION) {
                    const hc_task_id_t previous = owner;
                    owner = HC_TASK_CONTROL;
                    assert(!hc_communication_init(NULL, NULL, 0));
                    owner = HC_TASK_COMMUNICATION;
                    uint8_t key[16] = {1};
                    hc_espnow_peer_t p = {.mac = {2,0,0,0,0,2}, .lmk = {2}};
                    fail_start = service_scenario == 1;
                    assert(hc_communication_init(service_scenario ? key : NULL,
                        service_scenario ? &p : NULL, service_scenario ? 1 : 0));
                    assert(!hc_communication_service());
                    assert(hc_communication_enqueue(mac, key, 1) == ESP_ERR_INVALID_STATE);
                    assert(!hc_communication_init(NULL, NULL, 0));
                    owner = previous;
                }
                assert(hc_bootstrap_mark_prepared((hc_task_id_t)i));
            }
        }
        if (!ack && render_fault) hc_bootstrap_report_render_prepare_failure();
    } else assert(wait == portMAX_DELAY && (bits & mask));
    return bits;
}

static void boot(unsigned scenario)
{
    if (scenario == 1) fail_create = HC_TASK_COMMUNICATION;
    if (scenario == 2) fail_ack = HC_TASK_COMMUNICATION;
    if (scenario == 3) fail_prepare = HC_TASK_COMMUNICATION;
    if (scenario == 4) fail_ack = HC_TASK_SAFETY;
    if (scenario == 5) fail_ack = HC_TASK_INPUT;
    if (scenario == 6) fail_prepare = HC_TASK_MONITOR;
    if (scenario == 7) render_fault = true;
    if (scenario == 8) fail_create = HC_TASK_RENDER;
    if (scenario == 9) publication_failure = true;
    const bool success = scenario != 3 && scenario != 4 && scenario != 7 && scenario != 8 && scenario != 9;
    assert(hc_bootstrap_start(true) == success);
    assert(((bits >> 14) & 1U) == success);
    assert(((bits >> 15) & 1U) != success);
    hc_task_registry_entry_t e;
    if (!success) {
        for (unsigned i = 0; i < HC_TASK_COUNT; ++i)
            if (created[i]) assert(!hc_bootstrap_wait_task_release((hc_task_id_t)i));
        assert(!hc_tasks_get_control_handle());
        return;
    }
    const bool comm_allowed = HC_COMMUNICATION_ENABLED && !(scenario >= 1 && scenario <= 3);
    const bool input_allowed = scenario != 5;
    const bool monitor_allowed = HC_SYS_MONITOR_ENABLED && scenario != 6;
    assert(((bits >> 23) & 1U) == comm_allowed);
    assert(((bits >> 21) & 1U) == input_allowed);
    assert(((bits >> 18) & 1U) == monitor_allowed);
    assert(hc_tasks_get_entry(HC_TASK_COMMUNICATION, &e));
    assert(e.optional && !e.progress.wdt_required &&
           e.config.core == 0 && e.config.priority == 6 && e.config.stack_bytes == 4096);
    assert(hc_tasks_progress_timeout_us(HC_TASK_COMMUNICATION) == 1000000);
    if (!comm_allowed) {
        assert(!hc_bootstrap_wait_task_release(HC_TASK_COMMUNICATION));
        assert(!hc_tasks_mark_entry_started(HC_TASK_COMMUNICATION));
        assert(e.subsystem_status == (!HC_COMMUNICATION_ENABLED ? HC_SUBSYSTEM_DISABLED :
               scenario == 1 ? HC_SUBSYSTEM_FAILED : HC_SUBSYSTEM_TIMEOUT));
    }
    for (unsigned i = 0; i < HC_TASK_COUNT; ++i) {
        if (!created[i] || !hc_bootstrap_wait_task_release((hc_task_id_t)i)) continue;
        owner = (hc_task_id_t)i;
        assert(hc_bootstrap_mark_operation(owner));
        assert(hc_tasks_progress_start(owner) && hc_tasks_progress_complete(owner));
    }
    assert(adds == 4 && feeds == 4 && hc_tasks_mandatory_progress_ready());
    assert(hc_tasks_get_control_handle() == &tokens[HC_TASK_CONTROL]);
    if (scenario == 0) assert(created_count == 5U + HC_COMMUNICATION_ENABLED + HC_SYS_MONITOR_ENABLED);
    if (monitor_allowed) {
        owner = HC_TASK_MONITOR;
        assert(hc_tasks_progress_failed(owner, HC_TASK_COMMUNICATION) ==
               (HC_COMMUNICATION_ENABLED && !comm_allowed));
    }
}

/* Transport double: no permission checks, no real radio; only service contract. */
esp_err_t hc_espnow_start(const uint8_t pmk[HC_ESPNOW_RADIO_KEY_SIZE], const hc_espnow_peer_t *peers, size_t count)
{
    assert(owner == HC_TASK_COMMUNICATION && ++start_calls == 1);
    assert((bits & (1U << 16)) && !(bits & ((1U << 14) | (1U << 15))));
    hc_task_registry_entry_t e;
    assert(hc_tasks_get_entry(HC_TASK_COMMUNICATION, &e));
    assert(!e.operational && e.startup_status == HC_STARTUP_ACKNOWLEDGED);
    assert(pmk && peers && count == 1);
    radio.state = fail_start ? HC_ESPNOW_FAILED : HC_ESPNOW_READY;
    radio.last_error = fail_start ? ESP_FAIL : ESP_OK;
    radio.radio_config_valid = !fail_start;
    radio.channel = 6; radio.bandwidth_mhz = 20; radio.encrypted_peers = 1;
    radio.init_heap_valid = !fail_start;
    radio.internal_before = 200000; radio.internal_after_init = 150000;
    return radio.last_error;
}
esp_err_t hc_espnow_service(void)
{
    assert(owner == HC_TASK_COMMUNICATION && radio.state == HC_ESPNOW_READY);
    ++service_calls;
    if (timeout_next) {
        assert(pending); radio.state = HC_ESPNOW_FAILED; radio.last_error = ESP_ERR_TIMEOUT;
        radio.tx_locked = true; ++radio.tx_timeouts; pending = false;
        completion = true; last.outcome = HC_ESPNOW_TX_TIMEOUT; return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}
esp_err_t hc_espnow_send(const uint8_t dst[HC_ESPNOW_MAC_SIZE], const uint8_t *data, size_t n)
{
    assert(owner == HC_TASK_COMMUNICATION && radio.state == HC_ESPNOW_READY && !pending && !completion);
    assert(!memcmp(dst, mac, 6) && n > 0 && n <= 250 && send_calls < sizeof sent);
    sent[send_calls++] = data[0];
    if (send_error) { ++radio.tx_sdk_errors; return send_error; }
    pending = true; ++radio.tx_submitted; return ESP_OK;
}
bool hc_espnow_receive(hc_espnow_rx_t *r)
{
    assert(owner == HC_TASK_COMMUNICATION && r);
    if (!rx_left) return false;
    --rx_left; ++radio.rx_enqueued; *r = (hc_espnow_rx_t){.length = 1}; return true;
}
bool hc_espnow_take_completion(hc_espnow_completion_t *out)
{
    assert(owner == HC_TASK_COMMUNICATION && out);
    if (!completion) return false;
    *out = last; completion = false; return true;
}
esp_err_t hc_espnow_stop(void)
{
    assert(owner == HC_TASK_COMMUNICATION); ++stop_calls;
    if (stop_busy) { --stop_busy; return ESP_ERR_INVALID_STATE; }
    radio.cleanup_complete = true; radio.radio_config_valid = false; return ESP_OK;
}
bool hc_espnow_get_diagnostics(hc_espnow_diagnostics_t *out)
{
    assert(owner == HC_TASK_COMMUNICATION && start_calls && out);
    radio.tx_in_flight = pending; *out = radio; return true;
}
static void complete(void)
{ assert(pending); pending = false; completion = true; last.outcome = HC_ESPNOW_MAC_SUCCESS; ++radio.tx_mac_success; }
static hc_communication_metrics_t metrics(void)
{
    hc_communication_metrics_t m;
    assert(hc_tasks_get_communication_metrics(&m) && m.valid); return m;
}
static void run_service(void)
{
    now += 10;
    assert(hc_communication_service() && hc_tasks_progress_complete(HC_TASK_COMMUNICATION));
}
static void service(unsigned scenario)
{
    prepare_service = true;
    service_scenario = scenario;
    boot(0);
    owner = HC_TASK_CONTROL;
    assert(!hc_communication_init(NULL, NULL, 0) && !hc_communication_service());
    owner = HC_TASK_COMMUNICATION;
    hc_communication_metrics_t m;
    assert(!hc_tasks_get_communication_metrics(&m));
    uint8_t key[16] = {1};
    assert(!hc_communication_init(NULL, NULL, 0));
    run_service();
    m = metrics();
    if (scenario < 2) {
        assert(m.status == (scenario ? HC_SUBSYSTEM_FAILED : HC_SUBSYSTEM_NOT_INITIALIZED));
        assert(m.transport_valid == (scenario != 0) && !m.radio_config_valid);
        assert(start_calls == scenario && !service_calls && !send_calls && !stop_calls);
        assert(hc_communication_enqueue(mac,key,1) == ESP_ERR_INVALID_STATE);
        owner = HC_TASK_MONITOR;
        assert(!hc_tasks_publish_communication_metrics(&m) && !hc_communication_service());
        if (HC_SYS_MONITOR_ENABLED) {
            assert(!hc_tasks_progress_failed(owner, HC_TASK_COMMUNICATION));
            now += 1000000;
            assert(hc_tasks_progress_failed(owner, HC_TASK_COMMUNICATION));
        }
        assert(hc_tasks_get_control_handle());
        return;
    }
    assert(m.status == HC_SUBSYSTEM_READY && m.transport_valid && m.radio_config_valid);
    assert(m.init_heap_valid && m.internal_before == 200000 && m.internal_after_init == 150000);
    m.timestamp_us -= 1;
    assert(!hc_tasks_publish_communication_metrics(&m));
    uint8_t data[251] = {0}, bcast[6] = {255,255,255,255,255,255};
    assert(hc_communication_enqueue(bcast,data,1) == ESP_ERR_INVALID_ARG);
    assert(hc_communication_enqueue(mac,data,0) == ESP_ERR_INVALID_ARG);
    assert(hc_communication_enqueue(mac,data,251) == ESP_ERR_INVALID_ARG);
    for (unsigned i=0;i<8;++i) {
        data[0] = (uint8_t)i;
        assert(hc_communication_enqueue(mac,data,i ? 1 : 250) == ESP_OK);
    }
    assert(hc_communication_enqueue(mac,data,1) == ESP_ERR_NO_MEM);
    data[0] = 99; rx_left = 12;
    run_service();
    m = metrics();
    assert(rx_left == 4 && m.rx_unhandled == 8 && send_calls == 1 && sent[0] == 0);
    assert(m.tx_occupancy == 7 && m.tx_high_water == 8 && m.tx_queue_drops == 1 && pending);
    run_service();
    assert(rx_left == 0 && metrics().rx_unhandled == 12 && send_calls == 1);
    complete(); run_service();
    assert(send_calls == 2 && sent[1] == 1 && metrics().tx_completions == 1);
    complete(); send_error = ESP_ERR_NO_MEM; run_service();
    assert(send_calls == 3 && sent[2] == 2 && metrics().tx_submission_rejected == 1);
    send_error = ESP_OK; run_service();
    assert(send_calls == 4 && sent[3] == 3 && pending && metrics().tx_occupancy == 4);
    timeout_next = true; stop_busy = scenario == 3 ? 5U : 1U; run_service();
    m = metrics();
    assert(m.status == HC_SUBSYSTEM_FAILED && m.tx_locked && m.tx_discarded == 4 &&
           m.tx_occupancy == 0 && m.tx_timeouts == 1 && stop_calls == 1);
    if (scenario == 3) {
        for (unsigned i = 0; i < 6; ++i) run_service();
        assert(stop_calls == 5 && !metrics().cleanup_complete &&
               metrics().cleanup_error == ESP_ERR_INVALID_STATE);
    } else {
        run_service();
        assert(stop_calls == 2 && metrics().cleanup_complete && !metrics().radio_config_valid);
        run_service();
        assert(stop_calls == 2);
    }
    assert(start_calls == 1 && send_calls == 4);
    assert(hc_communication_enqueue(mac,data,1) == ESP_ERR_INVALID_STATE);
    owner = HC_TASK_MONITOR;
    if (HC_SYS_MONITOR_ENABLED)
        assert(!hc_tasks_progress_failed(owner,HC_TASK_COMMUNICATION)); /* functioning failed-radio owner */
    assert(hc_tasks_get_control_handle());
}
int main(int argc, char **argv)
{
    assert(argc == 3);
    unsigned n = (unsigned)strtoul(argv[2],NULL,10);
    if (!strcmp(argv[1],"boot")) boot(n);
    else if (!strcmp(argv[1],"service")) service(n);
    else abort();
    assert(!lock_depth);
    return 0;
}
