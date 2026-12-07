/* Function-level native modules against the counted floor: the same guest
 * results, admission only while the live bytes match, and a counted floor
 * (never a stop) when they do not. */
#include "segacd_native.h"
#include "m68k_floor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"line %u: %s\n",(unsigned)__LINE__,#x);exit(1);}}while(0)
extern const RecompModule fixture_a_func_module, fixture_b_func_module;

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
    FILE *f=fopen(path,"rb");CHECK(f && fread(m->bytes+0x1000,1,32,f)==32 && !fclose(f));
}
static void prepare(M68kStepContext *c, Memory *m)
{
    M68kStepBus bus={read8,read16,write8,write16,read16,0,0,0};m68k_step_init(c,&bus,m);
    CHECK(m68k_step_code_span(c,span));
    c->state.regs.PC=0x1000;c->state.regs.A[7]=0x800;c->state.regs.SR=0x2000;
}
static M68kStepResult run(SegaCDNativeCpu *cpu, Host *h)
{
    SegaCDNativeHost host={h,remaining,commit,level,interrupt,overlay_at,overlay_step,NULL};
    return segacd_native_run(cpu,&host,segacd_m68k_floor_step);
}
int main(int argc, char **argv)
{
    CHECK(argc==3);
    for(unsigned variant=0;variant<2;++variant) {
        const RecompModule *module=variant?&fixture_b_func_module:&fixture_a_func_module;
        M68kStepContext a,b;SegaCDNativeCpu floor_cpu,native_cpu;Host ha={0},hb={0};
        load(&floor_memory,argv[variant+1]);load(&native_memory,argv[variant+1]);
        segacd_native_store_clear();
        CHECK(segacd_native_store_region(native_memory.bytes,sizeof native_memory.bytes));
        prepare(&a,&floor_memory);prepare(&b,&native_memory);
        CHECK(segacd_native_init(&floor_cpu,0,&a,NULL,0));
        CHECK(segacd_native_init(&native_cpu,0,&b,&module,1));
        CHECK(run(&floor_cpu,&ha)==M68K_STEP_STOPPED);
        CHECK(run(&native_cpu,&hb)==M68K_STEP_STOPPED);
        /* Same architectural result and instruction count either way. */
        CHECK(!memcmp(&a.state.regs,&b.state.regs,sizeof a.state.regs));
        CHECK(!memcmp(floor_memory.bytes,native_memory.bytes,sizeof floor_memory.bytes));
        CHECK(a.state.regs.D[1]==(variant?5u:3u) && a.state.regs.A[7]==0x800);
        CHECK(a.state.instructions==(variant?27u:17u) && b.state.instructions==a.state.instructions);
        CHECK(floor_cpu.stats.floor_instructions==a.state.instructions && !floor_cpu.stats.native_instructions);
        CHECK(native_cpu.stats.native_instructions>0 && native_cpu.stats.proofs>0 && !native_cpu.stats.proof_failures);
        CHECK(native_cpu.stats.native_instructions+native_cpu.stats.floor_instructions==b.state.instructions);
        CHECK(ha.committed==a.state.cycles && hb.committed==b.state.cycles);
        printf("variant %u: floor %llu cycles, native %llu cycles (%llu native, %llu floor instructions)\n",variant,
            (unsigned long long)a.state.cycles,(unsigned long long)b.state.cycles,
            (unsigned long long)native_cpu.stats.native_instructions,(unsigned long long)native_cpu.stats.floor_instructions);

        /* A guest store into proven code retires the proof: the changed
         * routine runs on the counted floor, never the stale native body. */
        b.state.stopped=0;b.state.regs.PC=0x1000;b.state.regs.D[1]=0;
        uint64_t floor_before=native_cpu.stats.floor_instructions,failures=native_cpu.stats.proof_failures;
        m68k_step_write16(&b,0x1000,0x7002); /* moveq #2,d0 */
        CHECK(run(&native_cpu,&hb)==M68K_STEP_STOPPED);
        CHECK(b.state.regs.D[1]==2);
        CHECK(native_cpu.stats.proof_failures>failures && native_cpu.stats.floor_instructions>floor_before);
        /* Restored bytes prove again. */
        m68k_step_write16(&b,0x1000,variant?0x7005:0x7003);
        b.state.stopped=0;b.state.regs.PC=0x1000;b.state.regs.D[1]=0;
        uint64_t native_before=native_cpu.stats.native_instructions;floor_before=native_cpu.stats.floor_instructions;
        CHECK(run(&native_cpu,&hb)==M68K_STEP_STOPPED);
        CHECK(b.state.regs.D[1]==(variant?5u:3u) && native_cpu.stats.native_instructions>native_before);
        CHECK(native_cpu.stats.floor_instructions==floor_before);
        segacd_native_free(&floor_cpu);segacd_native_free(&native_cpu);
    }
    puts("Native modules match the floor, re-prove after stores and fall back when bytes change");
    return 0;
}
