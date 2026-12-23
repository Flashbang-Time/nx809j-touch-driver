/* SPDX-License-Identifier: GPL-2.0-only */
#include "syna_hid.h"

#include <string.h>

static uint16_t
SynaClamp16(uint32_t value, uint16_t maximum)
{
    return value > maximum ? maximum : (uint16_t)value;
}

void
SynaHidBuildTouchReport(const SynaTouchFrame *frame,
                        uint16_t logical_max_x,
                        uint16_t logical_max_y,
                        NxHidTouchReport *report)
{
    uint8_t source_index;
    uint8_t destination_index = 0;

    memset(report, 0, sizeof(*report));
    report->report_id = NX809J_TOUCH_REPORT_ID;
    report->scan_time = (uint16_t)(frame->timestamp & 0xffffu);

    for (source_index = 0;
         source_index < SYNA_TCM_MAX_CONTACTS &&
         destination_index < SYNA_TCM_MAX_CONTACTS;
         ++source_index) {
        const SynaContact *source = &frame->contacts[source_index];
        NxHidContact *destination;

        /* S3910V reports 1 for finger and 2 for gloved finger. */
        if (source->index >= SYNA_TCM_MAX_CONTACTS ||
            (source->classification != 1u && source->classification != 2u)) {
            continue;
        }

        destination = &report->contacts[destination_index++];
        destination->flags = NX_TOUCH_FLAG_TIP_SWITCH | NX_TOUCH_FLAG_CONFIDENCE;
        destination->contact_id = source->index;
        destination->x = SynaClamp16(source->x, logical_max_x);
        destination->y = SynaClamp16(source->y, logical_max_y);
    }

    report->contact_count = destination_index;
}

/* App info declares inclusive sensor bounds, independent of screen pixels.
 * The parser retains the raw samples for diagnostics. Clamp before multiplying.
 * Even 65535 * 2687 + 32767 fits in uint32_t. */
static uint16_t
SynaMapAxis(uint16_t value, uint16_t maximum, uint16_t logical)
{
    if (maximum == 0u) {
        return SynaClamp16(value, logical);
    }
    return (uint16_t)(((uint32_t)SynaClamp16(value, maximum) * logical +
                       maximum / 2u) / maximum);
}

void
SynaHidMapPanel(const SynaTouchFrame *frame,
                const SynaApplicationInfo *panel,
                NxHidTouchReport *report)
{
    uint8_t i;
    SynaHidBuildTouchReport(frame, UINT16_MAX, UINT16_MAX, report);
    for (i = 0; i < report->contact_count; ++i) {
        NxHidContact *point = &report->contacts[i];
        point->x = SynaMapAxis(point->x, panel->max_x, NX809J_LOGICAL_MAX_X);
        point->y = SynaMapAxis(point->y, panel->max_y, NX809J_LOGICAL_MAX_Y);
    }
}

/* One drag belongs to one finger. If it leaves while another remains,
 * release at its last position and wait for an empty frame. The caller
 * commits button state only after the HID submission succeeds. */
int
SynaHidMouseStep(SynaPointerState *state, const NxHidTouchReport *active,
                 NxHidMouseReport *report)
{
    const NxHidContact *point = NULL;
    uint8_t i;
    if (active->contact_count > SYNA_TCM_MAX_CONTACTS) {
        return 0;
    }
    if (!active->contact_count) {
        state->wait_for_lift = 0;
    }
    if (state->wait_for_lift) {
        return 0;
    }
    for (i = 0; i < active->contact_count; ++i) {
        const NxHidContact *candidate = &active->contacts[i];
        if ((candidate->flags & NX_TOUCH_FLAG_TIP_SWITCH) &&
            (!state->pressed || state->id == candidate->contact_id)) {
            point = candidate;
            break;
        }
    }
    if (point) {
        state->pressed = 1;
        state->id = point->contact_id;
        state->x = point->x;
        state->y = point->y;
    } else if (state->pressed) {
        state->pressed = 0;
        state->wait_for_lift = active->contact_count != 0;
    } else {
        return 0;
    }
    report->report_id = NX809J_MOUSE_REPORT_ID;
    report->buttons = state->pressed;
    report->x = SynaMapAxis(state->x, NX809J_LOGICAL_MAX_X, 32767u);
    report->y = SynaMapAxis(state->y, NX809J_LOGICAL_MAX_Y, 32767u);
    return 1;
}

void
SynaHidAppendReleases(const NxHidTouchReport *previous, NxHidTouchReport *report)
{
    unsigned int active_ids = 0;
    uint8_t i;

    if (report->contact_count > SYNA_TCM_MAX_CONTACTS ||
        previous->contact_count > SYNA_TCM_MAX_CONTACTS) {
        return;
    }
    for (i = 0; i < report->contact_count; ++i) {
        if (report->contacts[i].contact_id < SYNA_TCM_MAX_CONTACTS) {
            active_ids |= 1u << report->contacts[i].contact_id;
        }
    }
    for (i = 0; i < previous->contact_count &&
                report->contact_count < SYNA_TCM_MAX_CONTACTS; ++i) {
        const NxHidContact *old = &previous->contacts[i];
        NxHidContact *released;

        if (old->contact_id >= SYNA_TCM_MAX_CONTACTS ||
            (old->flags & NX_TOUCH_FLAG_TIP_SWITCH) == 0u ||
            (active_ids & (1u << old->contact_id)) != 0u) {
            continue;
        }
        active_ids |= 1u << old->contact_id;
        released = &report->contacts[report->contact_count++];
        *released = *old;
        released->flags &= (uint8_t)~NX_TOUCH_FLAG_TIP_SWITCH;
    }
}
