/* Function-level native execution for the Sega CD 68000s.
 *
 * Generated module bodies (m68k-recomp-core genesis profile, module mode) run
 * inside one activation per CPU slice. A body is admitted only after its
 * guarded bytes match the live program (extent FNV-1a 64), and stays admitted
 * until a store, remap, state load or mod write could have changed them.
 * Everything else runs on the counted interpreter floor; a miss never stops
 * the game. Interrupts, exceptions, RTE and STOP run at the activation top
 * level, never nested in native C frames. */
#ifndef SEGACD_NATIVE_H
#define SEGACD_NATIVE_H
#include <stddef.h>
#include <stdint.h>
#include "m68k_step.h"
#include "recomp_module.h"

enum { SEGACD_NATIVE_CACHE = 4096, SEGACD_NATIVE_LEDGER = 4096 };
typedef struct {
    uint32_t pc;
    uint64_t epoch;
    uint64_t fingerprint;          /* misses: hash of the live bytes at pc */
    const RecompModule *module;    /* NULL: a remembered miss */
    const RecompModuleResume *resume;
} SegaCDNativeSlot;
typedef struct {
    uint64_t native_instructions, floor_instructions;
    uint64_t dispatches, native_entries, abandons, proofs, proof_failures;
    uint64_t exceptions, interrupts, slices;
    uint64_t returns_elsewhere;    /* native calls whose guest return moved */
} SegaCDNativeStats;
/* Development seed ledger: where the floor was entered other than by
 * falling through from its previous instruction, with an FNV-1a 64 of the
 * 16 live bytes there (2 near the end of mapped memory). */
typedef struct { uint32_t pc; uint32_t count; uint64_t fingerprint; } SegaCDNativeMiss;
typedef struct {
    unsigned cpu;
    M68kStepContext *ctx;
    const RecompModule **modules;  /* most recently proven first */
    size_t count;
    SegaCDNativeSlot cache[SEGACD_NATIVE_CACHE];
    SegaCDNativeStats stats;
    SegaCDNativeMiss ledger[SEGACD_NATIVE_LEDGER];
    size_t ledger_used;
    uint64_t ledger_dropped;
    uint32_t floor_pc;             /* the last top-level floor instruction */
    int floor_valid;
} SegaCDNativeCpu;
typedef struct {
    void *user;
    /* Cycles this CPU may still run in its slice (0 ends it). */
    uint64_t (*remaining)(void *user);
    /* Charge executed cycles to this CPU's timeline. */
    void (*commit)(void *user, uint64_t cycles);
    /* Current interrupt level (0 none). */
    unsigned (*level)(void *user);
    /* With the context synchronised: accept this eligible level. */
    int (*interrupt)(void *user, unsigned level);
    /* Instruction overlays: is there one at pc; run the one at the context
     * PC (0 none, else 1 with its result; MISS means its guard failed). */
    int (*overlay_at)(void *user, uint32_t pc);
    int (*overlay_step)(void *user, M68kStepResult *result);
    const uint8_t *overlay_pages;   /* NULL when this CPU has none */
} SegaCDNativeHost;

int segacd_native_init(SegaCDNativeCpu *, unsigned cpu, M68kStepContext *,
                       const RecompModule *const *modules, size_t count);
void segacd_native_free(SegaCDNativeCpu *);
/* Run one slice. Returns OK, STOPPED or the fault. */
M68kStepResult segacd_native_run(SegaCDNativeCpu *, const SegaCDNativeHost *,
                                 M68kStepResult (*floor)(M68kStepContext *));
/* Charge the active activation's cycles now (before a nested WAIT owner). */
void segacd_native_commit(void);
/* Add host-imposed cycles (a DMA stall) to the active activation. */
void segacd_native_charge(uint32_t cycles);
/* The CPU running native code, or -1. */
int segacd_native_active_cpu(void);
/* Ask the active activation to return to its top level. */
void segacd_native_request_stop(void);
/* Code-identity observers. The epoch is bumped by every invalidation. */
extern uint64_t g_segacd_code_epoch;
void segacd_native_invalidate(void);
void segacd_native_store(const uint8_t *, size_t);
/* Forget every registered store region (a new machine owns its memories). */
void segacd_native_store_clear(void);
/* Validated code lives in these physical stores (prg, word, work RAM ...). */
int segacd_native_store_region(const uint8_t *base, size_t bytes);
#endif
