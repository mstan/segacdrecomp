#include "segacd_native.h"
#include "genesis_runtime.h"
#include "recomp_module_runtime.h"
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

/* ---- generated-code contract (genesis_runtime.h), one active CPU ---------- */
M68KState g_cpu;
uint32_t g_cycle_accumulator, g_vblank_threshold;
uint64_t g_native_insn_count, g_native_span_count;
static int s_rte_pending;
int *g_rte_pending_ptr = &s_rte_pending;
int g_split_sp_popped, g_early_return, g_ws_margin;
uint64_t g_frame_count;
GenesisNativeCallFrame *g_recomp_native_frame;
uint64_t g_native_direct_calls, g_native_direct_tails;
uint64_t g_segacd_code_epoch = 1;
int g_segacd_native_stop;
const uint8_t *g_segacd_overlay_pages;

/* Fast non-unwinding escape on GCC/Clang; portable setjmp elsewhere. */
#if defined(__GNUC__) || defined(__clang__)
typedef void *NativeEscape[5];
#define ESCAPE_SET(e) __builtin_setjmp(e)
#define ESCAPE_JUMP(e) __builtin_longjmp(e, 1)
#else
typedef jmp_buf NativeEscape;
#define ESCAPE_SET(e) setjmp(e)
#define ESCAPE_JUMP(e) longjmp(e, 1)
#endif

enum { REQ_NONE, REQ_PC, REQ_EXCEPTION, REQ_RTE, REQ_RESUME, REQ_STOP, REQ_FAULT };
typedef struct Activation {
    SegaCDNativeCpu *cpu;
    const SegaCDNativeHost *host;
    NativeEscape escape;
    struct Activation *previous;
    /* The interrupted activation's globals (nested WAIT owner). */
    M68KState saved_cpu;
    uint32_t saved_accumulator, saved_threshold;
    uint64_t saved_insn;
    int saved_stop, saved_rte, saved_split;
    GenesisNativeCallFrame *saved_frame;
    const uint8_t *saved_pages;
    /* This activation. */
    uint64_t committed, insn_base;
    int request;
    uint32_t request_pc, request_return;
    unsigned request_vector, request_cycles;
    uint16_t request_sr;
} Activation;
static Activation *s_active;

/* ---- code identity ------------------------------------------------------- */
typedef struct { const uint8_t *base; size_t bytes; uint8_t *marks; int any; } Store;
enum { STORE_LIMIT = 8 };
static Store s_stores[STORE_LIMIT];
static int s_store_count;

void segacd_native_store_clear(void)
{
    for (int i = 0; i < s_store_count; ++i) free(s_stores[i].marks);
    memset(s_stores, 0, sizeof s_stores);
    s_store_count = 0;
    segacd_native_invalidate();
}
int segacd_native_store_region(const uint8_t *base, size_t bytes)
{
    for (int i = 0; i < s_store_count; ++i)
        if (s_stores[i].base == base) return s_stores[i].bytes == bytes;
    if (!base || !bytes || s_store_count == STORE_LIMIT) return 0;
    uint8_t *marks = calloc((bytes + 7) / 8, 1);
    if (!marks) return 0;
    s_stores[s_store_count++] = (Store){base, bytes, marks, 0};
    return 1;
}
void segacd_native_invalidate(void)
{
    ++g_segacd_code_epoch;
    for (int i = 0; i < s_store_count; ++i)
        if (s_stores[i].any) {
            memset(s_stores[i].marks, 0, (s_stores[i].bytes + 7) / 8);
            s_stores[i].any = 0;
        }
}
void segacd_native_store(const uint8_t *p, size_t n)
{
    if (!p) { segacd_native_invalidate(); return; }
    for (int i = 0; i < s_store_count; ++i) {
        Store *s = &s_stores[i];
        if (!s->any || p < s->base || p >= s->base + s->bytes) continue;
        size_t at = (size_t)(p - s->base), end = at + n > s->bytes ? s->bytes : at + n;
        for (; at < end && (at & 7); ++at)
            if (s->marks[at >> 3] & (1u << (at & 7))) { segacd_native_invalidate(); return; }
        for (; at + 8 <= end; at += 8)
            if (s->marks[at >> 3]) { segacd_native_invalidate(); return; }
        for (; at < end; ++at)
            if (s->marks[at >> 3] & (1u << (at & 7))) { segacd_native_invalidate(); return; }
        return;
    }
}
static void mark(const uint8_t *p, size_t n)
{
    for (int i = 0; i < s_store_count; ++i) {
        Store *s = &s_stores[i];
        if (p < s->base || p >= s->base + s->bytes) continue;
        size_t at = (size_t)(p - s->base), end = at + n > s->bytes ? s->bytes : at + n;
        for (; at < end; ++at) s->marks[at >> 3] |= (uint8_t)(1u << (at & 7));
        s->any = 1;
        return;
    }
    /* Outside every registered store: immutable ROM. */
}
static uint64_t fnv(const uint8_t *p, size_t n)
{
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * UINT64_C(1099511628211);
    return h;
}
static const uint8_t *live(M68kStepContext *ctx, uint32_t a, size_t n)
{
    return n && ctx->code_span ? ctx->code_span(ctx->user, a, n) : NULL;
}
static int prove(SegaCDNativeCpu *cpu, const RecompModule *m, int index)
{
    RecompModuleState *state = &m->state[index];
    if (state->epoch == g_segacd_code_epoch) return 1;
    /* A failure holds for the epoch: its bytes are marked like a proven
     * body's, so a store that could make it match bumps the epoch. */
    if (state->rejected == g_segacd_code_epoch) return 0;
    const RecompModuleBody *b = &m->bodies[index];
    ++cpu->stats.proofs;
    size_t n = b->end - b->begin;
    const uint8_t *p = n ? live(cpu->ctx, b->begin, n) : NULL;
    if (n && (!p || fnv(p, n) != b->hash)) {
        ++cpu->stats.proof_failures;
        if (p) mark(p, n);
        state->rejected = g_segacd_code_epoch;
        return 0;
    }
    if (n) mark(p, n);
    state->epoch = g_segacd_code_epoch;
    return 1;
}

/* ---- registry and lookup ------------------------------------------------- */
int segacd_native_init(SegaCDNativeCpu *cpu, unsigned which, M68kStepContext *ctx,
                       const RecompModule *const *modules, size_t count)
{
    memset(cpu, 0, sizeof *cpu);
    cpu->cpu = which;
    cpu->ctx = ctx;
    if (count) {
        cpu->modules = malloc(count * sizeof *cpu->modules);
        if (!cpu->modules) return 0;
        memcpy(cpu->modules, modules, count * sizeof *cpu->modules);
    }
    cpu->count = count;
    return 1;
}
void segacd_native_free(SegaCDNativeCpu *cpu)
{
    free(cpu->modules);
    cpu->modules = NULL;
    cpu->count = 0;
}
static const RecompModuleResume *find_resume(const RecompModule *m, uint32_t pc)
{
    if (pc < m->base || pc - m->base >= m->size) return NULL;
    unsigned lo = 0, hi = m->resume_count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (m->resume[mid].pc < pc) lo = mid + 1; else hi = mid;
    }
    return lo < m->resume_count && m->resume[lo].pc == pc ? &m->resume[lo] : NULL;
}
static uint64_t fingerprint(M68kStepContext *ctx, uint32_t pc)
{
    size_t n = 16;
    const uint8_t *p = live(ctx, pc, n);
    if (!p) p = live(ctx, pc, n = 2);
    return p ? fnv(p, n) : 0;
}
static const RecompModuleResume *lookup(SegaCDNativeCpu *cpu, uint32_t pc, const RecompModule **out)
{
    SegaCDNativeSlot *slot = &cpu->cache[(pc >> 1) & (SEGACD_NATIVE_CACHE - 1)];
    if (slot->pc == pc && slot->epoch == g_segacd_code_epoch) {
        if (slot->module) { *out = slot->module; return slot->resume; }
        /* A remembered miss holds while the bytes at pc are unchanged. */
        if (slot->fingerprint == fingerprint(cpu->ctx, pc)) return NULL;
    }
    for (size_t i = 0; i < cpu->count; ++i) {
        const RecompModule *m = cpu->modules[i];
        const RecompModuleResume *r = find_resume(m, pc);
        if (!r || !prove(cpu, m, r->index)) continue;
        if (i) { memmove(cpu->modules + 1, cpu->modules, i * sizeof *cpu->modules); cpu->modules[0] = m; }
        *slot = (SegaCDNativeSlot){pc, g_segacd_code_epoch, 0, m, r};
        *out = m;
        return r;
    }
    *slot = (SegaCDNativeSlot){pc, g_segacd_code_epoch, fingerprint(cpu->ctx, pc), NULL, NULL};
    return NULL;
}
static void record_miss(SegaCDNativeCpu *cpu, uint32_t pc)
{
#if SEGACD_NATIVE_LEDGER_ENABLED
    /* Straight-line flow from the previous floor instruction (at most one
     * 10-byte instruction ahead) is not a new entry. */
    if (cpu->floor_valid && pc > cpu->floor_pc && pc <= cpu->floor_pc + 10u) return;
    uint64_t fp = fingerprint(cpu->ctx, pc);
    size_t lo = 0, hi = cpu->ledger_used;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const SegaCDNativeMiss *e = &cpu->ledger[mid];
        if (e->pc < pc || (e->pc == pc && e->fingerprint < fp)) lo = mid + 1; else hi = mid;
    }
    if (lo < cpu->ledger_used && cpu->ledger[lo].pc == pc && cpu->ledger[lo].fingerprint == fp) {
        ++cpu->ledger[lo].count;
        return;
    }
    if (cpu->ledger_used == SEGACD_NATIVE_LEDGER) { ++cpu->ledger_dropped; return; }
    memmove(cpu->ledger + lo + 1, cpu->ledger + lo, (cpu->ledger_used - lo) * sizeof *cpu->ledger);
    cpu->ledger[lo] = (SegaCDNativeMiss){pc, 1, fp};
    ++cpu->ledger_used;
#else
    (void)cpu; (void)pc;
#endif
}

/* ---- activation ---------------------------------------------------------- */
static SEGACD_NORETURN void leave(int request)
{
    s_active->request = request;
    ++s_active->cpu->stats.abandons;
    ESCAPE_JUMP(s_active->escape);
}
void segacd_native_abandon(uint32_t pc)
{
    s_active->request_pc = pc & 0xFFFFFFu;
    leave(REQ_PC);
}
void segacd_native_prove(const RecompModule *m, int body, uint32_t entry)
{
    if (!prove(s_active->cpu, m, body)) segacd_native_abandon(entry);
}
void segacd_native_exception(unsigned vector, uint32_t return_pc, unsigned cycles)
{
    s_active->request_vector = vector;
    s_active->request_return = return_pc & 0xFFFFFFu;
    s_active->request_cycles = cycles;
    leave(REQ_EXCEPTION);
}
void segacd_native_returned_elsewhere(uint32_t pc)
{
    ++s_active->cpu->stats.returns_elsewhere;
    segacd_native_abandon(pc);
}
void segacd_native_rte(void) { leave(REQ_RTE); }
void segacd_native_resume(void) { leave(REQ_RESUME); }
void segacd_native_stop_cpu(uint16_t sr, uint32_t next_pc)
{
    s_active->request_sr = sr;
    s_active->request_pc = next_pc & 0xFFFFFFu;
    leave(REQ_STOP);
}
static SEGACD_NORETURN void native_fault(M68kStepResult reason, uint32_t a)
{
    M68kStepContext *ctx = s_active->cpu->ctx;
    ctx->state.fault = (uint8_t)reason;
    ctx->state.fault_address = a & 0xFFFFFFu;
    leave(REQ_FAULT);
}
void segacd_native_commit(void)
{
    Activation *a = s_active;
    if (!a) return;
    uint64_t done = g_cycle_accumulator;
    if (done > a->committed) { a->host->commit(a->host->user, done - a->committed); a->committed = done; }
}
void segacd_native_charge(uint32_t cycles)
{
    if (!s_active) return;
    g_cycle_accumulator += cycles;
    if (g_cycle_accumulator >= g_vblank_threshold) glue_check_vblank();
}
void segacd_native_step(uint32_t pc, uint64_t epoch)
{
    pc &= 0xFFFFFFu;
    if (g_segacd_native_stop || g_segacd_code_epoch != epoch ||
        s_active->host->overlay_at(s_active->host->user, pc))
        segacd_native_abandon(pc);
}
int segacd_native_active_cpu(void) { return s_active ? (int)s_active->cpu->cpu : -1; }
void segacd_native_request_stop(void) { if (s_active) g_segacd_native_stop = 1; }
void glue_check_vblank(void)
{
    Activation *a = s_active;
    segacd_native_commit();
    uint64_t left = a->host->remaining(a->host->user);
    if (!left) { g_segacd_native_stop = 1; g_vblank_threshold = UINT32_MAX; return; }
    if (left > 0x40000000u) left = 0x40000000u;
    g_vblank_threshold = g_cycle_accumulator + (uint32_t)left;
}
static void native_wait(uint32_t a, int write)
{
    M68kStepContext *ctx = s_active->cpu->ctx;
    segacd_native_commit();
    if (!ctx->bus.wait || !ctx->bus.wait(ctx->user, a, write)) native_fault(M68K_STEP_NO_WAIT_HANDLER, a);
}

/* ---- guest memory for generated code ------------------------------------- */
uint8_t m68k_read8(uint32_t a)
{
    M68kStepContext *c = s_active->cpu->ctx;
    uint8_t v = 0;
    a &= 0xFFFFFFu;
    for (;;) {
        M68kStepBusResult r = c->bus.read8(c->user, a, &v);
        if (r == M68K_BUS_OK) return v;
        if (r != M68K_BUS_WAIT) native_fault(M68K_STEP_BUS_ERROR, a);
        native_wait(a, 0);
    }
}
uint16_t m68k_read16(uint32_t a)
{
    M68kStepContext *c = s_active->cpu->ctx;
    uint16_t v = 0;
    a &= 0xFFFFFFu;
    if (a & 1u) native_fault(M68K_STEP_ADDRESS_ERROR, a);
    for (;;) {
        M68kStepBusResult r = c->bus.read16(c->user, a, &v);
        if (r == M68K_BUS_OK) return v;
        if (r != M68K_BUS_WAIT) native_fault(M68K_STEP_BUS_ERROR, a);
        native_wait(a, 0);
    }
}
uint32_t m68k_read32(uint32_t a)
{
    uint32_t high = m68k_read16(a);
    return (high << 16) | m68k_read16(a + 2u);
}
void m68k_write8(uint32_t a, uint8_t v)
{
    M68kStepContext *c = s_active->cpu->ctx;
    a &= 0xFFFFFFu;
    for (;;) {
        M68kStepBusResult r = c->bus.write8(c->user, a, v);
        if (r == M68K_BUS_OK) return;
        if (r != M68K_BUS_WAIT) native_fault(M68K_STEP_BUS_ERROR, a);
        native_wait(a, 1);
    }
}
void m68k_write16(uint32_t a, uint16_t v)
{
    M68kStepContext *c = s_active->cpu->ctx;
    a &= 0xFFFFFFu;
    if (a & 1u) native_fault(M68K_STEP_ADDRESS_ERROR, a);
    for (;;) {
        M68kStepBusResult r = c->bus.write16(c->user, a, v);
        if (r == M68K_BUS_OK) return;
        if (r != M68K_BUS_WAIT) native_fault(M68K_STEP_BUS_ERROR, a);
        native_wait(a, 1);
    }
}
void m68k_write32(uint32_t a, uint32_t v)
{
    m68k_write16(a, (uint16_t)(v >> 16));
    m68k_write16(a + 2u, (uint16_t)v);
}

/* ---- call machinery for generated code ----------------------------------- */
/* Run the native body owning addr, or leave for the top level to dispatch. */
static void enter_address(uint32_t addr)
{
    const RecompModule *m = NULL;
    const RecompModuleResume *r = lookup(s_active->cpu, addr & 0xFFFFFFu, &m);
    if (!r) segacd_native_abandon(addr);
    ++s_active->cpu->stats.native_entries;
    r->body(addr & 0xFFFFFFu);
}
void recomp_native_drain(GenesisNativeCallFrame *frame)
{
    while (frame->pending) {
        uint32_t addr = frame->addr;
        void (*fn)(void) = frame->function;
        frame->pending = 0;
        frame->function = NULL;
        if (fn) fn(); else enter_address(addr);
        if (g_rte_pending) break;
    }
}
void recomp_tail_call(uint32_t addr)
{
    GenesisNativeCallFrame *frame = g_recomp_native_frame;
    if (!frame) segacd_native_abandon(addr);
    frame->addr = addr & 0xFFFFFFu;
    frame->function = NULL;
    frame->pending = 1;
}
void recomp_call_func(RecompFuncPtr fn)
{
    GenesisNativeCallFrame frame = {0, 0, g_recomp_native_frame, 0};
    g_recomp_native_frame = &frame;
    fn();
    if (frame.pending) recomp_native_drain(&frame);
    g_recomp_native_frame = frame.prev;
}
void recomp_call_addr(uint32_t addr)
{
    GenesisNativeCallFrame frame = {1, addr & 0xFFFFFFu, g_recomp_native_frame, 0};
    g_recomp_native_frame = &frame;
    recomp_native_drain(&frame);
    g_recomp_native_frame = frame.prev;
}
void call_by_address(uint32_t addr) { recomp_call_addr(addr); }
void hybrid_jmp_interpret(uint32_t target_pc) { segacd_native_abandon(target_pc); }
void hybrid_call_interpret(uint32_t target_pc) { segacd_native_abandon(target_pc); }
void recomp_push_return(uint32_t ret_addr)
{
    g_cpu.A[7] -= 4u;
    m68k_write32(g_cpu.A[7], ret_addr);
}
uint32_t recomp_resolve_ram_trampoline(uint32_t addr) { return addr; }
int recomp_dispatch_ram_stub(uint32_t addr) { (void)addr; return 0; }
/* SR writes: keep the 68000 stack shadow, and let a lowered mask deliver. */
void glue_sr_written(void)
{
    M68kStepContext *ctx = s_active->cpu->ctx;
    if (!(g_cpu.SR & 0x2000u) && (ctx->state.regs.SR & 0x2000u)) {
        ctx->state.ssp = g_cpu.A[7];
        g_cpu.A[7] = g_cpu.USP;
    }
    ctx->state.regs.SR = g_cpu.SR;
    g_segacd_native_stop = 1;
}
void genesis_reset_devices(void)
{
    M68kStepContext *ctx = s_active->cpu->ctx;
    if (ctx->bus.reset_devices) ctx->bus.reset_devices(ctx->user);
}

/* ---- the top level of one slice ----------------------------------------- */
static void to_context(M68kStepContext *ctx)
{
    ctx->state.regs.SR = g_cpu.SR;
    memcpy(ctx->state.regs.D, g_cpu.D, sizeof g_cpu.D);
    memcpy(ctx->state.regs.A, g_cpu.A, sizeof g_cpu.A);
    ctx->state.regs.PC = g_cpu.PC & 0xFFFFFFu;
    ctx->state.regs.USP = g_cpu.USP;
}
static void from_context(const M68kStepContext *ctx)
{
    memcpy(g_cpu.D, ctx->state.regs.D, sizeof g_cpu.D);
    memcpy(g_cpu.A, ctx->state.regs.A, sizeof g_cpu.A);
    g_cpu.SR = ctx->state.regs.SR;
    g_cpu.PC = ctx->state.regs.PC;
    g_cpu.USP = ctx->state.regs.USP;
}
/* Charge cycles the context itself retired (floor, exceptions). */
static void charge_context(M68kStepContext *ctx, uint64_t before)
{
    uint64_t spent = ctx->state.cycles - before;
    ctx->state.cycles = before;
    g_cycle_accumulator += (uint32_t)spent;
    if (g_cycle_accumulator >= g_vblank_threshold) glue_check_vblank();
}

M68kStepResult segacd_native_run(SegaCDNativeCpu *cpu, const SegaCDNativeHost *host,
                                 M68kStepResult (*floor)(M68kStepContext *))
{
    M68kStepContext *ctx = cpu->ctx;
    if (ctx->state.fault) return (M68kStepResult)ctx->state.fault;
    Activation a_storage;
    Activation *a = &a_storage;
    memset(a, 0, sizeof *a);
    a->cpu = cpu;
    a->host = host;
    a->previous = s_active;
    if (s_active) {
        a->saved_cpu = g_cpu;
        a->saved_accumulator = g_cycle_accumulator;
        a->saved_threshold = g_vblank_threshold;
        a->saved_insn = g_native_insn_count;
        a->saved_stop = g_segacd_native_stop;
        a->saved_rte = s_rte_pending;
        a->saved_split = g_split_sp_popped;
        a->saved_frame = g_recomp_native_frame;
        a->saved_pages = g_segacd_overlay_pages;
    }
    s_active = a;
    uint64_t start_cycles = ctx->state.cycles;
    a->insn_base = g_native_insn_count;
    g_cycle_accumulator = 0;
    g_vblank_threshold = 0;
    g_segacd_native_stop = 0;
    g_segacd_overlay_pages = host->overlay_pages;
    from_context(ctx);
    ++cpu->stats.slices;
    M68kStepResult result = M68K_STEP_OK;
    glue_check_vblank();

    if (ESCAPE_SET(a->escape)) {
        /* An abandoned native path: every C frame above is gone, the guest
         * state is complete at an instruction boundary. */
        a = s_active;
        cpu = a->cpu;
        ctx = cpu->ctx;
        int request = a->request;
        a->request = REQ_NONE;
        if (request == REQ_PC) g_cpu.PC = a->request_pc;
        else if (request == REQ_FAULT) { result = (M68kStepResult)ctx->state.fault; goto done; }
        else {
            to_context(ctx);
            uint64_t before = ctx->state.cycles;
            if (request == REQ_EXCEPTION) {
                ++cpu->stats.exceptions;
                m68k_step_exception(ctx, a->request_vector, a->request_return, a->request_cycles);
                ctx->state.cycles += ctx->charge;
            } else if (request == REQ_RTE) {
                m68k_step_rte(ctx);
            } else if (request == REQ_STOP) {
                ctx->state.regs.PC = a->request_pc;
                m68k_step_stop(ctx, a->request_sr);
            }
            ctx->charge = 0;
            from_context(ctx);
            charge_context(ctx, before);
            if (ctx->state.fault) { result = (M68kStepResult)ctx->state.fault; goto done; }
        }
    }
    for (;;) {
        g_recomp_native_frame = NULL;
        s_rte_pending = 0;
        g_split_sp_popped = 0;
        if (ctx->state.fault) { result = (M68kStepResult)ctx->state.fault; break; }
        if (g_segacd_native_stop) {
            g_segacd_native_stop = 0;
            if (g_vblank_threshold == UINT32_MAX) break;
        }
        unsigned level = host->level(host->user);
        if (level && (level == 7 ? ctx->state.irq_pins != 7 : level > ((g_cpu.SR >> 8) & 7u))) {
            to_context(ctx);
            uint64_t before = ctx->state.cycles;
            if (host->interrupt(host->user, level)) {
                ++cpu->stats.interrupts;
                cpu->floor_valid = 0;
                from_context(ctx);
                charge_context(ctx, before);
                continue;
            }
        } else ctx->state.irq_pins = (uint8_t)level;
        if (ctx->state.stopped) { result = M68K_STEP_STOPPED; break; }
        if (g_vblank_threshold == UINT32_MAX) break;
        uint32_t pc = g_cpu.PC & 0xFFFFFFu;
        int overlay = host->overlay_pages && host->overlay_at(host->user, pc);
        if (overlay) {
            to_context(ctx);
            uint64_t before = ctx->state.cycles;
            M68kStepResult step = M68K_STEP_MISS;
            (void)host->overlay_step(host->user, &step);
            if (step != M68K_STEP_MISS) {
                from_context(ctx);
                charge_context(ctx, before);
                if (step != M68K_STEP_OK) { result = step; break; }
                continue;
            }
        }
        const RecompModule *m = NULL;
        /* An overlay whose guard failed runs the original on the floor. */
        const RecompModuleResume *r = overlay ? NULL : lookup(cpu, pc, &m);
        ++cpu->stats.dispatches;
        if (r) {
            cpu->floor_valid = 0;
            GenesisNativeCallFrame frame = {0, 0, NULL, 0};
            g_recomp_native_frame = &frame;
            r->body(pc);
            if (frame.pending) {
                /* A tail edge out of the top level: continue there. */
                g_cpu.PC = frame.addr;
                continue;
            }
            /* A body returns only through a guest RTS, which popped the
             * real return address into PC. */
            continue;
        }
        record_miss(cpu, pc);
        to_context(ctx);
        /* The qa-stop developer profile links no floor: report the miss. */
        if (!floor) { result = M68K_STEP_MISS; break; }
        uint64_t before = ctx->state.cycles;
        M68kStepResult step = floor(ctx);
        cpu->stats.floor_instructions += step == M68K_STEP_OK;
        cpu->floor_pc = pc;
        cpu->floor_valid = 1;
        from_context(ctx);
        charge_context(ctx, before);
        if (step != M68K_STEP_OK) { result = step; break; }
    }
done:
    to_context(ctx);
    segacd_native_commit();
    cpu->stats.native_instructions += g_native_insn_count - a->insn_base;
    ctx->state.instructions += g_native_insn_count - a->insn_base;
    ctx->state.cycles = start_cycles + g_cycle_accumulator;
    s_active = a->previous;
    if (s_active) {
        g_cpu = a->saved_cpu;
        g_cycle_accumulator = a->saved_accumulator;
        g_vblank_threshold = a->saved_threshold;
        g_native_insn_count = a->saved_insn;
        g_segacd_native_stop = a->saved_stop;
        s_rte_pending = a->saved_rte;
        g_split_sp_popped = a->saved_split;
        g_recomp_native_frame = a->saved_frame;
        g_segacd_overlay_pages = a->saved_pages;
    } else g_segacd_overlay_pages = NULL;
    return result;
}
