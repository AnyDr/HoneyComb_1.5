#include "hc_enp_catalogue.h"
#include "animation_registry.h"

#include <limits.h>
#include <string.h>

#include "hc_enp_metric_records.inc"

enum { CAT_DEVICE = 1, CAT_CAPABILITY, CAT_COMMAND, CAT_ANIMATION,
       CAT_PARAMETER, CAT_TELEMETRY, CAT_DIAGNOSTIC };
enum { FLAG_RANGE = 1, FLAG_DESCRIPTOR = 2,
       CMD_SUPPORTED = 1, CMD_RECOVERY_VARIANT = 2, CMD_DYNAMIC_GUARD = 4,
       PERM_CONTROL = 2 };
enum { STATE_STANDBY = 1u << 2, STATE_STARTING = 1u << 3,
       STATE_ACTIVE = 1u << 4, STATE_STOPPING = 1u << 5,
       STATE_EMERGENCY = 1u << 6 };
typedef struct {
    uint8_t data[HC_CATALOGUE_RECORD_MAX];
    size_t length;
    bool ok;
} record_t;

static void append(record_t *r, const void *data, size_t length)
{
    if (!r->ok || length > sizeof(r->data) - r->length) {
        r->ok = false;
        return;
    }
    memcpy(r->data + r->length, data, length);
    r->length += length;
}

static void integer(record_t *r, uint64_t value, unsigned width)
{
    uint8_t bytes[8];
    for (unsigned i = 0; i < width; ++i) bytes[i] = (uint8_t)(value >> (i * 8));
    append(r, bytes, width);
}

static bool utf8(const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n;) {
        unsigned lead = p[i++], rest, value, minimum;
        if (lead < 0x80) continue;
        if (lead >= 0xc2 && lead <= 0xdf) { rest = 1; value = lead & 31u; minimum = 0x80; }
        else if (lead >= 0xe0 && lead <= 0xef) { rest = 2; value = lead & 15u; minimum = 0x800; }
        else if (lead >= 0xf0 && lead <= 0xf4) { rest = 3; value = lead & 7u; minimum = 0x10000; }
        else return false;
        if (rest > n - i) return false;
        while (rest--) {
            unsigned next = p[i++];
            if ((next & 0xc0u) != 0x80u) return false;
            value = (value << 6) | (next & 63u);
        }
        if (value < minimum || value > 0x10ffffu ||
            (value >= 0xd800u && value <= 0xdfffu)) return false;
    }
    return true;
}

static void string(record_t *r, const char *value, size_t maximum, bool optional)
{
    if (!value) value = "";
    size_t n = 0;
    while (n <= maximum && value[n]) ++n;
    if (n > maximum || (!optional && !n) || !utf8((const unsigned char *)value, n)) {
        r->ok = false;
        return;
    }
    integer(r, n, 1);
    append(r, value, n);
}

static void start(record_t *r)
{
    r->ok = true;
    r->length = 2; /* Canonical u16 body length, excluding prefix. */
}

static bool finish(record_t *r)
{
    if (!r->ok || r->length <= 2) return false;
    size_t n = r->length - 2;
    r->data[0] = (uint8_t)n;
    r->data[1] = (uint8_t)(n >> 8);
    return true;
}

static bool device(record_t *r, const hc_catalogue_identity_t *i)
{
    if (!i || !i->device_id || i->device_type != 1) return false;
    start(r);
    integer(r, i->device_id, 8);
    integer(r, i->device_type, 2);
    append(r, i->mac, sizeof(i->mac));
    string(r, i->name, 48, false);
    string(r, i->hardware_revision, 48, true);
    string(r, i->firmware_version, 48, false);
    integer(r, ENP_MAJOR, 1);
    integer(r, ENP_MINOR, 1);
    string(r, i->mcu, 48, false);
    string(r, i->build_id, 48, true);
    return finish(r);
}

/* Exact approved A.2 IDs. Network service availability is conservative until
 * the corresponding service is implemented. Local Safety is unchanged. */
static const char *const capabilities[] = {
    "Power Control", "Brightness Control", "Animation Selection",
    "Animation Parameters", "Temperature Monitoring", "Current Monitoring",
    "Power Monitoring", "Energy Monitoring", "Safety Protection",
    "Manual Recovery", "Remote Diagnostics", "Telemetry Subscriptions",
    "Diagnostic Subscriptions"
};

static bool capability(record_t *r, size_t index)
{
    if (index >= sizeof(capabilities) / sizeof(capabilities[0])) return false;
    start(r);
    integer(r, index + 1, 2);
    integer(r, 1, 2);
    /* Ordinary control and read services implemented. Manual recovery
     * and subscriptions remain unavailable; live readiness is separate. */
    integer(r, index <= 8 || index == 10, 1);
    string(r, capabilities[index], 48, false);
    return finish(r);
}

typedef struct {
    uint8_t type, flags;
    int32_t minimum, maximum, step;
    const char *name, *unit;
} arg_t;
static const arg_t raw_delta = {ENP_VALUE_I32, FLAG_RANGE, INT32_MIN, INT32_MAX, 1, "Delta", "raw"};
static const arg_t brightness = {ENP_VALUE_U8, FLAG_RANGE, 0, 255, 1, "Brightness", "raw"};
static const arg_t steps = {ENP_VALUE_I32, FLAG_RANGE, INT32_MIN, INT32_MAX, 1, "Steps", "steps"};
static const arg_t parameter_steps = {ENP_VALUE_I32, FLAG_DESCRIPTOR, 0, 0, 0, "Steps", "steps"};
static const arg_t parameter_value = {ENP_VALUE_I32, FLAG_DESCRIPTOR, 0, 0, 0, "Value", ""};
static const arg_t animation_id = {ENP_VALUE_U16, FLAG_DESCRIPTOR, 0, 0, 0, "Animation ID", ""};
static const arg_t parameter_id = {ENP_VALUE_U16, FLAG_DESCRIPTOR, 0, 0, 0, "Parameter ID", ""};
static const arg_t limit = {ENP_VALUE_U8, FLAG_RANGE, 0, 1, 1, "Limit", ""};

typedef struct {
    uint16_t op;
    const char *name;
    uint16_t states;
    uint8_t flags, count;
    const arg_t *args[3];
} command_t;
#define ACTIVE STATE_ACTIVE
#define GUARD CMD_DYNAMIC_GUARD
/* Wire definitions, not an alternative admission authority. Ordinary
 * command support is advertised; manual recovery stays unavailable in M. */
static const command_t commands[] = {
    {ENP_ADJUST_BRIGHTNESS, "ADJUST_BRIGHTNESS", ACTIVE, GUARD, 1, {&raw_delta}},
    {ENP_POWER_ON, "POWER_ON", STATE_STANDBY | STATE_STARTING | ACTIVE, GUARD | CMD_RECOVERY_VARIANT, 0, {0}},
    {ENP_POWER_OFF, "POWER_OFF", STATE_STANDBY | ACTIVE | STATE_STOPPING | STATE_EMERGENCY, GUARD, 0, {0}},
    {ENP_SELECT_ANIMATION, "SELECT_ANIMATION", ACTIVE, GUARD, 1, {&animation_id}},
    {ENP_NEXT_ANIMATION, "NEXT_ANIMATION", ACTIVE, GUARD, 0, {0}},
    {ENP_PREVIOUS_ANIMATION, "PREVIOUS_ANIMATION", ACTIVE, GUARD, 0, {0}},
    {ENP_ADJUST_ANIMATION_PARAMETER, "ADJUST_ANIMATION_PARAMETER", ACTIVE, GUARD, 3,
     {&animation_id, &parameter_id, &parameter_steps}},
    {ENP_SET_ANIMATION_PARAMETER, "SET_ANIMATION_PARAMETER", ACTIVE, GUARD, 3,
     {&animation_id, &parameter_id, &parameter_value}},
    {ENP_SET_BRIGHTNESS, "SET_BRIGHTNESS", ACTIVE, GUARD, 1, {&brightness}},
    {ENP_STEP_BRIGHTNESS, "STEP_BRIGHTNESS", ACTIVE, GUARD, 1, {&steps}},
    {ENP_ADJUST_PRIMARY_PARAMETER, "ADJUST_PRIMARY_PARAMETER", ACTIVE, GUARD, 1, {&parameter_steps}},
    {ENP_SET_PRIMARY_PARAMETER_LIMIT, "SET_PRIMARY_PARAMETER_LIMIT", ACTIVE, GUARD, 1, {&limit}},
};
#undef ACTIVE
#undef GUARD

static bool command(record_t *r, size_t index)
{
    if (index >= sizeof(commands) / sizeof(commands[0])) return false;
    const command_t *c = &commands[index];
    start(r);
    integer(r, c->op, 2);
    string(r, c->name, 48, false);
    integer(r, PERM_CONTROL, 1);
    integer(r, c->states, 2);
    integer(r, (c->flags & ~CMD_RECOVERY_VARIANT) | CMD_SUPPORTED, 1);
    integer(r, c->count, 1);
    for (size_t j = 0; j < c->count; ++j) {
        const arg_t *a = c->args[j];
        integer(r, a->type, 1);
        integer(r, a->flags, 1);
        integer(r, (uint32_t)a->minimum, 4);
        integer(r, (uint32_t)a->maximum, 4);
        integer(r, (uint32_t)a->step, 4);
        string(r, a->name, 48, false);
        string(r, a->unit, 16, true);
    }
    return finish(r);
}

static bool animation(record_t *r, const hc_animation_descriptor_t *d)
{
    if (!d || d->parameter_count > UINT8_MAX) return false;
    start(r);
    integer(r, d->id, 2);
    string(r, d->name, 48, false);
    integer(r, d->frame_interval_us != 0, 1);
    integer(r, d->primary_parameter_id, 2);
    integer(r, d->parameter_count, 1);
    integer(r, d->frame_interval_us, 4);
    return finish(r);
}

static bool parameter(record_t *r, const hc_animation_descriptor_t *d, size_t index)
{
    if (!d || !d->parameters || index >= d->parameter_count) return false;
    const hc_animation_parameter_descriptor_t *p = &d->parameters[index];
    start(r);
    integer(r, p->id, 2);
    integer(r, d->id, 2);
    string(r, p->name, 48, false);
    string(r, p->units, 16, true);
    integer(r, (uint32_t)p->minimum, 4);
    integer(r, (uint32_t)p->maximum, 4);
    integer(r, (uint32_t)p->default_value, 4);
    integer(r, (uint32_t)p->step, 4);
    integer(r, p->behavior, 1);
    return finish(r);
}

/* One streaming visitor for summary and arbitrary slices. CRC is only
 * calculated during initialization; metric chunks copy directly from Flash. */
typedef struct {
    uint32_t size, crc, offset;
    uint16_t count, wanted, copied;
    uint8_t *out;
} sink_t;

static bool visit(sink_t *s, const uint8_t *bytes, size_t n)
{
    if (n > ENP_CATALOGUE_MAX - s->size) return false;
    if (!s->out) {
        for (size_t j = 0; j < n; ++j) {
            s->crc ^= bytes[j];
            for (unsigned i = 0; i < 8; ++i)
                s->crc = (s->crc >> 1) ^ ((s->crc & 1u) ? UINT32_C(0xedb88320) : 0u);
        }
    } else {
        const uint32_t end = s->size + (uint32_t)n;
        const uint32_t wanted_end = s->offset + s->wanted;
        const uint32_t begin = s->size > s->offset ? s->size : s->offset;
        const uint32_t stop = end < wanted_end ? end : wanted_end;
        if (stop > begin) {
            size_t length = stop - begin;
            memcpy(s->out + s->copied, bytes + begin - s->size, length);
            s->copied += (uint16_t)length;
        }
    }
    s->size += (uint32_t)n;
    return true;
}

static bool emit(sink_t *s, record_t *r)
{
    if (s->count >= 256 || !visit(s, r->data, r->length)) return false;
    ++s->count;
    return true;
}

static bool stream(const hc_catalogue_t *c, uint8_t id, sink_t *s)
{
    if (id == CAT_DEVICE) {
        s->count = 1;
        return visit(s, c->device_record, c->device_length);
    }
    if (id == CAT_TELEMETRY) {
        s->count = HC_TELEMETRY_COUNT;
        return visit(s, s_telemetry_records, sizeof(s_telemetry_records));
    }
    if (id == CAT_DIAGNOSTIC) {
        s->count = HC_DIAGNOSTIC_COUNT;
        return visit(s, s_diagnostic_records, sizeof(s_diagnostic_records));
    }
    record_t r;
    if (id == CAT_CAPABILITY || id == CAT_COMMAND) {
        const size_t count = id == CAT_CAPABILITY ?
            sizeof(capabilities) / sizeof(capabilities[0]) : sizeof(commands) / sizeof(commands[0]);
        for (size_t j = 0; j < count; ++j) {
            if (!(id == CAT_CAPABILITY ? capability(&r, j) : command(&r, j)) ||
                !emit(s, &r)) return false;
            if (s->out && s->copied == s->wanted) break;
        }
        return true;
    }
    if (id != CAT_ANIMATION && id != CAT_PARAMETER) return false;
    size_t count;
    if (hc_animation_registry_count(&count) != ESP_OK ||
        count > HC_ANIMATION_REGISTRY_CAPACITY) return false;
    for (size_t j = 0; j < count; ++j) {
        const hc_animation_descriptor_t *d;
        if (hc_animation_registry_at(j, &d) != ESP_OK || !d) return false;
        /* Never advertise the isolated diagnostic-only effect. */
        if (d->id == HC_ANIMATION_DIAG_PROGRESSIVE_FILL) continue;
        if (id == CAT_ANIMATION) {
            if (!animation(&r, d) || !emit(s, &r)) return false;
        } else {
            if (!d->parameters || d->parameter_count > UINT8_MAX) return false;
            for (size_t p = 0; p < d->parameter_count; ++p) {
                if (!parameter(&r, d, p) || !emit(s, &r)) return false;
                if (s->out && s->copied == s->wanted) return true;
            }
        }
        if (s->out && s->copied == s->wanted) break;
    }
    return true;
}

static void write_le(uint8_t *p, uint32_t value, unsigned width)
{
    for (unsigned j = 0; j < width; ++j) p[j] = (uint8_t)(value >> (8u * j));
}

static uint32_t read_le(const uint8_t *p, unsigned width)
{
    uint32_t value = 0;
    for (unsigned j = 0; j < width; ++j) value |= (uint32_t)p[j] << (8u * j);
    return value;
}

bool hc_catalogue_init(hc_catalogue_t *c, const hc_catalogue_identity_t *identity)
{
    if (!c) return false;
    memset(c, 0, sizeof(*c));
    if (hc_animation_registry_validate() != ESP_OK) return false;
    {
        record_t r;
        if (!device(&r, identity)) return false;
        c->device_length = (uint16_t)r.length;
        memcpy(c->device_record, r.data, r.length);
    }
    c->summary[0] = HC_CATALOGUE_COUNT;
    for (uint8_t id = 1; id <= HC_CATALOGUE_COUNT; ++id) {
        sink_t s = {.crc = UINT32_MAX};
        if (!stream(c, id, &s) || !s.count ||
            s.count > (id == CAT_DIAGNOSTIC ? 384u : 256u)) return false;
        uint8_t *p = c->summary + 1 + (id - 1u) * 13u;
        p[0] = id;
        write_le(p + 1, 1, 2);
        write_le(p + 3, s.count, 2);
        write_le(p + 5, s.size, 4);
        write_le(p + 9, s.crc ^ UINT32_MAX, 4);
    }
    c->ready = true;
    return true;
}

bool hc_catalogue_summary(const hc_catalogue_t *c, bool read_authorized,
                          uint8_t *out, size_t capacity, size_t *written)
{
    if (!written) return false;
    *written = 0;
    const size_t length = read_authorized ? HC_CATALOGUE_SUMMARY_SIZE : 1;
    if (!c || !c->ready || !out || capacity < length) return false;
    if (read_authorized) memcpy(out, c->summary, length);
    else out[0] = 0;
    *written = length;
    return true;
}

bool hc_catalogue_chunk(const hc_catalogue_t *c, uint8_t id,
                        uint32_t offset, uint16_t length, uint8_t *out, size_t capacity)
{
    if (!c || !c->ready || !id || id > HC_CATALOGUE_COUNT || !out ||
        !length || length > ENP_CHUNK_MAX || length > capacity) return false;
    const uint32_t size = read_le(c->summary + 1 + (id - 1u) * 13u + 5, 4);
    if (offset >= size || length > size - offset) return false;
    sink_t s = {.offset = offset, .wanted = length, .out = out};
    return stream(c, id, &s) && s.copied == length;
}
