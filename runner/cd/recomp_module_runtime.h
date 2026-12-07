/* Sega CD hooks for function-level module code (m68k-recomp-core
 * runtime/recomp_module.h). Generated bodies run inside one CPU activation
 * of segacd_native.c. The guest stack, registers and memory are always
 * complete at an instruction boundary, so an activation may abandon every
 * native C frame there and resume at the same PC from its top level. */
#ifndef SEGACD_RECOMP_MODULE_RUNTIME_H
#define SEGACD_RECOMP_MODULE_RUNTIME_H
#include <stdint.h>

/* Bumped whenever validated code bytes may have changed (a store into them,
 * a memory remap, a state load or a mod write). */
extern uint64_t g_segacd_code_epoch;
/* Nonzero when the activation must return to its top level at the next
 * instruction boundary: slice end, an interrupt made eligible, a device
 * register write. */
extern int g_segacd_native_stop;
/* 256-byte pages of the active CPU holding instruction overlays, or NULL. */
extern const uint8_t *g_segacd_overlay_pages;

#if defined(__GNUC__) || defined(__clang__)
#define SEGACD_NORETURN __attribute__((noreturn))
#elif defined(_MSC_VER)
#define SEGACD_NORETURN __declspec(noreturn)
#else
#define SEGACD_NORETURN _Noreturn
#endif

/* Prove a body against the live bytes; abandons to `entry` when it fails. */
void segacd_native_prove(const RecompModule *, int body, uint32_t entry);
/* Slow path of GEN_MODULE_STEP: returns only when pc may run natively. */
void segacd_native_step(uint32_t pc, uint64_t epoch);
/* Return to the activation top level with PC = pc. */
SEGACD_NORETURN void segacd_native_abandon(uint32_t pc);
SEGACD_NORETURN void segacd_native_exception(unsigned vector, uint32_t return_pc, unsigned cycles);
SEGACD_NORETURN void segacd_native_rte(void);
SEGACD_NORETURN void segacd_native_resume(void);
SEGACD_NORETURN void segacd_native_stop_cpu(uint16_t sr, uint32_t next_pc);
/* A native callee returned somewhere other than its call site (its return
 * slot was rewritten, replaced or skipped): continue at pc from the top level. */
SEGACD_NORETURN void segacd_native_returned_elsewhere(uint32_t pc);

#define GEN_MODULE_ENTER(index, entry) \
    const uint64_t _module_epoch = g_segacd_code_epoch; \
    if ((GEN_MODULE)->state[(index)].epoch != _module_epoch) \
        segacd_native_prove(GEN_MODULE, (index), (entry))
#define GEN_MODULE_STEP(pc) \
    do { \
        if (g_segacd_native_stop | (g_segacd_code_epoch != _module_epoch) | \
            (g_segacd_overlay_pages != 0 && \
             ((g_segacd_overlay_pages[(uint32_t)(pc) >> 11] >> (((uint32_t)(pc) >> 8) & 7u)) & 1u))) \
            segacd_native_step((pc), _module_epoch); \
    } while (0)
#define GEN_MODULE_EXCEPTION(vector, return_pc, cycles) \
    segacd_native_exception((vector), (return_pc), (cycles))
#define GEN_MODULE_RTE() segacd_native_rte()
#define GEN_MODULE_RESUME() segacd_native_resume()
#define GEN_MODULE_STOP(sr, next_pc) segacd_native_stop_cpu((uint16_t)(sr), (next_pc))
/* RTS follows the guest stack; the caller checks where it really went. */
#define GEN_MODULE_RTS() \
    do { \
        uint32_t _rts_sp = g_cpu.A[7]; \
        g_cpu.PC = m68k_read32(_rts_sp) & 0xFFFFFFu; \
        g_cpu.A[7] = _rts_sp + 4u; \
    } while (0)
#define GEN_MODULE_RETURNED(return_pc) \
    do { \
        if ((g_cpu.PC & 0xFFFFFFu) != (uint32_t)(return_pc)) \
            segacd_native_returned_elsewhere(g_cpu.PC); \
    } while (0)
#define GEN_MODULE_CONTINUE(pc) segacd_native_abandon(pc)
#endif
