/* Development hit map: every installed module's entries are recorded when, and
 * only when, they execute; the map file names each module with its bitmap. */
#define SEGACD_CATALOG_HITS 1
#include "segacd_coordinator.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"line %u: %s\n",(unsigned)__LINE__,#x);exit(1);}}while(0)
static SegaCD cd;
static SegaCDCoordinator c;
static uint8_t bios[SEGACD_BIOS_BYTES];
static void to_102(M68kStepContext *cpu){cpu->charge=4;cpu->state.regs.PC=0x102;}
static void to_100(M68kStepContext *cpu){cpu->charge=4;cpu->state.regs.PC=0x100;}
static void never(M68kStepContext *cpu){(void)cpu;CHECK(!"a guarded-out or shadowed entry ran");}
/* 0x104 holds zero bytes, so its NOP guard never matches. */
static const M68kStepEntry first_entries[]={{0x100,{0x4e71},1,4,to_102},{0x104,{0x4e71},1,4,never}};
static const M68kStepEntry second_entries[]={{0x100,{0x4e71},1,4,never},{0x102,{0x4e71},1,4,to_100}};
static const M68kStepModule first={"hits-first",0x100,8,0,first_entries,2};
static const M68kStepModule second={"hits-second",0x100,8,0,second_entries,2};
static const M68kStepModule *const modules[]={&first,&second};
static void put32(uint8_t *p,uint32_t v)
{p[0]=(uint8_t)(v>>24);p[1]=(uint8_t)(v>>16);p[2]=(uint8_t)(v>>8);p[3]=(uint8_t)v;}
static int line_for(const char *text,const char *name,char *out,size_t size)
{
    const char *at=strstr(text,name);
    if(!at)return 0;
    const char *end=strchr(at,'\n');size_t n=end?(size_t)(end-at):strlen(at);
    if(n>=size)return 0;
    memcpy(out,at,n);out[n]=0;return 1;
}
int main(int argc,char **argv)
{
    const char *path=argc>1?argv[1]:"catalog-hits-test.txt";
    put32(bios,0xff1000);put32(bios+4,0x100);
    bios[0x100]=bios[0x102]=0x4e;bios[0x101]=bios[0x103]=0x71;
    CHECK(segacd_init(&cd,bios,sizeof bios));
    CHECK(segacd_coordinator_init(&c,&cd,NULL,NULL));
    CHECK(segacd_coordinator_modules(&c,SEGACD_MAIN,modules,2));
    /* Installing the same list again keeps one record per module. */
    CHECK(segacd_coordinator_modules(&c,SEGACD_MAIN,modules,2));
    SegaCDCatalogLookup cache;segacd_catalog_lookup_reset(&cache);
    M68kStepContext *cpu=&c.cpu[0];
    for(unsigned round=0;round<3;++round) {
        cpu->state.regs.PC=0x100;
        CHECK(segacd_catalog_execute(&cache,cpu,modules,2)==M68K_STEP_OK&&cpu->state.regs.PC==0x102);
        CHECK(segacd_catalog_execute(&cache,cpu,modules,2)==M68K_STEP_OK&&cpu->state.regs.PC==0x100);
    }
    cpu->state.regs.PC=0x104;
    CHECK(segacd_catalog_execute(&cache,cpu,modules,2)==M68K_STEP_MISS);
    size_t module_count=0,entry_count=0;
    CHECK(segacd_catalog_hits_write(path,&module_count,&entry_count)==2);
    CHECK(module_count==2&&entry_count==4);
    FILE *file=fopen(path,"rb");CHECK(file);
    char text[1024]={0};size_t got=fread(text,1,sizeof text-1,file);fclose(file);
    CHECK(got>0&&!strncmp(text,"SEGACD_CATALOG_HITS 1\n",22));
    char line[128];
    CHECK(line_for(text,"hits-first ",line,sizeof line)&&!strcmp(line,"hits-first 2 1 01"));
    CHECK(line_for(text,"hits-second ",line,sizeof line)&&!strcmp(line,"hits-second 2 1 02"));
    CHECK(segacd_catalog_hits_write(NULL,&module_count,&entry_count)==2);
    remove(path);
    puts("catalog hit map ok");
    return 0;
}
