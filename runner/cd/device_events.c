#include "device_events.h"

#if SEGACD_DEVICE_EVENTS_ENABLED
#include <stdlib.h>

uint32_t g_segacd_event_frame;
static SegaCDDeviceEvent *s_ring;
static uint64_t s_recorded;
static int s_failed;

void segacd_device_event(unsigned kind, unsigned a, uint32_t b, uint32_t c, uint64_t clock)
{
    if (!s_ring) {
        if (s_failed) return;
        s_ring = calloc(SEGACD_DEVICE_EVENTS, sizeof *s_ring);
        if (!s_ring) { s_failed = 1; return; }
    }
    SegaCDDeviceEvent *e = &s_ring[s_recorded & (SEGACD_DEVICE_EVENTS - 1u)];
    e->clock = clock;
    e->frame = g_segacd_event_frame;
    e->kind = (uint16_t)kind;
    e->a = (uint16_t)a;
    e->b = b;
    e->c = c;
    ++s_recorded;
}

size_t segacd_device_events_query(uint32_t first, uint32_t last,
                                  void (*out)(void *, const SegaCDDeviceEvent *), void *user)
{
    if (!s_ring) return 0;
    uint64_t begin = s_recorded > SEGACD_DEVICE_EVENTS ? s_recorded - SEGACD_DEVICE_EVENTS : 0;
    size_t n = 0;
    for (uint64_t i = begin; i < s_recorded; ++i) {
        const SegaCDDeviceEvent *e = &s_ring[i & (SEGACD_DEVICE_EVENTS - 1u)];
        if (e->frame < first || e->frame > last) continue;
        out(user, e);
        ++n;
    }
    return n;
}

void segacd_device_events_totals(uint64_t *recorded, uint64_t *evicted)
{
    if (recorded) *recorded = s_recorded;
    if (evicted) *evicted = s_recorded > SEGACD_DEVICE_EVENTS ? s_recorded - SEGACD_DEVICE_EVENTS : 0;
}

static const char *kind_name(unsigned kind)
{
    switch (kind) {
    case SEGACD_EV_CDD_COMMAND: return "cdd-command";
    case SEGACD_EV_CDD_STATUS: return "cdd-status";
    case SEGACD_EV_FADER: return "fader";
    case SEGACD_EV_CDDA_TRANSPORT: return "cdda-transport";
    case SEGACD_EV_PCM_WRITE: return "pcm-write";
    case SEGACD_EV_COMM: return "comm";
    case SEGACD_EV_LEVEL: return "level";
    case SEGACD_EV_CDD_TRACK: return "cdd-track";
    case SEGACD_EV_BACKUP_WRITE: return "backup-write";
    default: return "unknown";
    }
}

int segacd_device_event_format(const SegaCDDeviceEvent *e, char *out, size_t n)
{
    return snprintf(out, n, "frame=%u clock=%llu %s a=%u b=0x%X c=0x%X",
                    e->frame, (unsigned long long)e->clock, kind_name(e->kind),
                    (unsigned)e->a, (unsigned)e->b, (unsigned)e->c);
}
#else
typedef int segacd_device_events_disabled;
#endif
