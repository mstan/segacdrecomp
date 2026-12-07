/* Always-on Sega CD device event ring (development builds; compiled out of
 * player builds). Every drive command and state change, fader write, CD-DA
 * transport change, PCM control write, Main/Sub communication change, backup
 * RAM write and a
 * per-frame output level per audio source is recorded from power-on with
 * its frame number and 12.5 MHz clock. Probes query a frame window after the
 * fact (debug server "events FIRST LAST", or the --dump file); nothing is
 * armed at probe time. The newest SEGACD_DEVICE_EVENTS entries are kept. */
#ifndef SEGACD_DEVICE_EVENTS_H
#define SEGACD_DEVICE_EVENTS_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifndef SEGACD_DEVICE_EVENTS_ENABLED
#define SEGACD_DEVICE_EVENTS_ENABLED 0
#endif

enum { SEGACD_DEVICE_EVENTS = 1u << 20 };

typedef enum {
    SEGACD_EV_CDD_COMMAND = 1,  /* a=command, b=packet nibbles 1..8, c=lba after */
    SEGACD_EV_CDD_STATUS = 2,   /* a=new status, b=old status, c=lba */
    SEGACD_EV_FADER = 3,        /* a=0, b=fader word */
    SEGACD_EV_CDDA_TRANSPORT = 4, /* a=new transport, b=old transport */
    SEGACD_EV_PCM_WRITE = 5,    /* a=register (7 control, 8 channel off mask), b=value */
    SEGACD_EV_COMM = 6,         /* a=register offset (0x0E/0x0F flags, 0x10.. words), b=new, c=old */
    SEGACD_EV_LEVEL = 7,        /* a=source (0 PCM, 1 CD-DA), b=peak |sample|, c=samples */
    SEGACD_EV_CDD_TRACK = 8,    /* a=track now playing, b=previous track, c=lba */
    SEGACD_EV_BACKUP_WRITE = 9  /* b=backup RAM byte offset, c=value */
} SegaCDDeviceEventKind;

typedef struct {
    uint64_t clock;      /* 12.5 MHz device clock where the source has one */
    uint32_t frame;      /* machine frame when recorded */
    uint16_t kind, a;
    uint32_t b, c;
} SegaCDDeviceEvent;

#if SEGACD_DEVICE_EVENTS_ENABLED
extern uint32_t g_segacd_event_frame;
void segacd_device_event(unsigned kind, unsigned a, uint32_t b, uint32_t c, uint64_t clock);
/* Events whose frame lies in [first, last], oldest first; returns the count
 * written. A window older than the ring's retention reports what remains. */
size_t segacd_device_events_query(uint32_t first, uint32_t last,
                                  void (*out)(void *, const SegaCDDeviceEvent *), void *user);
/* Text form of one event (one line, no newline). */
int segacd_device_event_format(const SegaCDDeviceEvent *, char *, size_t);
/* Recorded and evicted totals. */
void segacd_device_events_totals(uint64_t *recorded, uint64_t *evicted);
#define SEGACD_DEVICE_EVENT(kind, a, b, c, clock) \
    segacd_device_event((kind), (a), (b), (c), (clock))
#else
#define SEGACD_DEVICE_EVENT(kind, a, b, c, clock) ((void)0)
#endif
#endif
