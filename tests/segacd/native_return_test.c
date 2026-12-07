/* Native calls follow the guest's real return (tests/segacd/return_fixture.c):
 * a callee that rewrites, replaces, pushes over or skips its return slot, never
 * returns, or leaves through RTR/RTE continues where the guest went. The native
 * run must equal the interpreter-only run exactly: registers, memory,
 * instruction count and cycles. */
#include "segacd_native.h"
#include "m68k_floor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"line %u: %s\n",(unsigned)__LINE__,#x);exit(1);}}while(0)
extern const RecompModule returns_func_module;

typedef struct { uint8_t bytes[0x2000]; } Memory;
static M68kStepBusResult read8(void *u, uint32_t a, uint8_t *v)
{Memory *m=u;if(a>=sizeof m->bytes)return M68K_BUS_FAULT;*v=m->bytes[a];return M68K_BUS_OK;}
static M68kStepBusResult read16(void *u, uint32_t a, uint16_t *v)
{Memory *m=u;if(a+1>=sizeof m->bytes)return M68K_BUS_FAULT;*v=(uint16_t)((m->bytes[a]<<8)|m->bytes[a+1]);return M68K_BUS_OK;}
static M68kStepBusResult write8(void *u, uint32_t a, uint8_t v)
{Memory *m=u;if(a>=sizeof m->bytes)return M68K_BUS_FAULT;m->bytes[a]=v;segacd_native_store(m->bytes+a,1);return M68K_BUS_OK;}
static M68kStepBusResult write16(void *u, uint32_t a, uint16_t v)
{
    Memory *m=u;if(a+1>=sizeof m->bytes)return M68K_BUS_FAULT;
    m->bytes[a]=(uint8_t)(v>>8);m->bytes[a+1]=(uint8_t)v;segacd_native_store(m->bytes+a,2);return M68K_BUS_OK;
}
static const uint8_t *span(void *u, uint32_t a, size_t n)
{Memory *m=u;return a<sizeof m->bytes&&n<=sizeof m->bytes-a?m->bytes+a:NULL;}

typedef struct { uint64_t committed; } Host;
static uint64_t remaining(void *u){(void)u;return UINT64_C(1)<<40;}
static void commit(void *u, uint64_t cycles){((Host *)u)->committed+=cycles;}
static unsigned level(void *u){(void)u;return 0;}
static int interrupt(void *u, unsigned l){(void)u;(void)l;return 0;}
static int overlay_at(void *u, uint32_t pc){(void)u;(void)pc;return 0;}
static int overlay_step(void *u, M68kStepResult *r){(void)u;(void)r;return 0;}

static Memory floor_memory, native_memory;
static void load(Memory *m, const char *path)
{
    memset(m,0,sizeof *m);
    FILE *f=fopen(path,"rb");CHECK(f && fread(m->bytes+0x1000,1,0x200,f)==0x200 && !fclose(f));
}
static void prepare(M68kStepContext *c, Memory *m)
{
    M68kStepBus bus={read8,read16,write8,write16,read16,0,0,0};m68k_step_init(c,&bus,m);
    CHECK(m68k_step_code_span(c,span));
    c->state.regs.PC=0x1000;c->state.regs.A[7]=0x800;c->state.regs.SR=0x2000;
}
static M68kStepResult run(SegaCDNativeCpu *cpu, Host *h, int with_floor)
{
    SegaCDNativeHost host={h,remaining,commit,level,interrupt,overlay_at,overlay_step,NULL};
    return segacd_native_run(cpu,&host,with_floor?segacd_m68k_floor_step:NULL);
}
int main(int argc, char **argv)
{
    CHECK(argc==2);
    const RecompModule *module=&returns_func_module;
    M68kStepContext a,b;SegaCDNativeCpu floor_cpu,native_cpu;Host ha={0},hb={0};
    load(&floor_memory,argv[1]);load(&native_memory,argv[1]);
    segacd_native_store_clear();
    CHECK(segacd_native_store_region(native_memory.bytes,sizeof native_memory.bytes));
    prepare(&a,&floor_memory);prepare(&b,&native_memory);
    CHECK(segacd_native_init(&floor_cpu,0,&a,NULL,0));
    CHECK(segacd_native_init(&native_cpu,0,&b,&module,1));
    CHECK(run(&floor_cpu,&ha,1)==M68K_STEP_STOPPED);
    CHECK(run(&native_cpu,&hb,1)==M68K_STEP_STOPPED);
    /* The interpreter result is the program's specification. */
    CHECK(a.state.regs.D[0]==8 && a.state.regs.D[1]==7 && a.state.regs.D[6]==2);
    CHECK(!a.state.regs.D[2] && !a.state.regs.D[3] && !a.state.regs.D[4] && !a.state.regs.D[5]);
    CHECK(a.state.regs.A[7]==0x800 && a.state.regs.PC==0x1060);
    /* Native equals the interpreter exactly. */
    CHECK(!memcmp(&a.state.regs,&b.state.regs,sizeof a.state.regs));
    CHECK(!memcmp(floor_memory.bytes,native_memory.bytes,sizeof floor_memory.bytes));
    CHECK(a.state.instructions==b.state.instructions && a.state.cycles==b.state.cycles);
    CHECK(ha.committed==a.state.cycles && hb.committed==b.state.cycles);
    /* Native code ran, and the moved returns left through the top level. */
    CHECK(native_cpu.stats.native_instructions*2>b.state.instructions);
    CHECK(native_cpu.stats.returns_elsewhere>=4);
    printf("returns: %llu instructions (%llu native, %llu floor), %llu cycles, %llu returns elsewhere\n",
        (unsigned long long)b.state.instructions,(unsigned long long)native_cpu.stats.native_instructions,
        (unsigned long long)native_cpu.stats.floor_instructions,(unsigned long long)b.state.cycles,
        (unsigned long long)native_cpu.stats.returns_elsewhere);

    /* A miss with no floor linked (the qa-stop profile) reports MISS and
     * stops; it never calls a missing interpreter. */
    M68kStepContext c;SegaCDNativeCpu bare;Host hc={0};
    load(&floor_memory,argv[1]);prepare(&c,&floor_memory);
    CHECK(segacd_native_init(&bare,0,&c,NULL,0));
    CHECK(run(&bare,&hc,0)==M68K_STEP_MISS && c.state.regs.PC==0x1000 && !c.state.instructions);
    segacd_native_free(&floor_cpu);segacd_native_free(&native_cpu);segacd_native_free(&bare);
    puts("Native returns follow the guest stack and match the interpreter");
    return 0;
}
