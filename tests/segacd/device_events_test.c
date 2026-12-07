/* Device event ring: mapped Sub writes (fader, drive packets, PCM, comm,
 * backup RAM) are recorded from power-on with frame numbers, queried after
 * the fact by frame window, and the oldest entries are evicted first. */
#include "segacd.h"
#include "device_events.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"line %u: %s\n",(unsigned)__LINE__,#x);exit(1);}}while(0)
#if !SEGACD_DEVICE_EVENTS_ENABLED
#error "device_events_test needs the development ring"
#endif
static SegaCD cd;
static uint8_t bios[SEGACD_BIOS_BYTES];
static SegaCDDeviceEvent seen[64];
static size_t seen_count;

static void collect(void *user,const SegaCDDeviceEvent *e)
{(void)user;if(seen_count<64)seen[seen_count]=*e;++seen_count;}
static size_t query(uint32_t first,uint32_t last)
{seen_count=0;return segacd_device_events_query(first,last,collect,NULL);}
static const SegaCDDeviceEvent *find(unsigned kind,unsigned a)
{
    for(size_t n=0;n<seen_count&&n<64;++n)if(seen[n].kind==kind&&seen[n].a==a)return &seen[n];
    return NULL;
}
static void write_port(unsigned reg,uint8_t value)
{CHECK(segacd_write8(&cd,SEGACD_SUB,0xFF8000u+reg,value)==SEGACD_OK);}
static void command(unsigned opcode)
{
    uint8_t packet[10]={0};unsigned sum=0;
    packet[0]=(uint8_t)opcode;
    if(opcode==3){packet[5]=2;packet[7]=3;}
    for(unsigned n=0;n<9;++n)sum+=packet[n];
    packet[9]=(uint8_t)(~sum&15u);
    for(unsigned n=0;n<10;++n)write_port(0x42+n,packet[n]);
}
static int read_sector(void *unused,int32_t lba,uint8_t raw[2352])
{(void)unused;(void)lba;memset(raw,0x11,2352);return 1;}
static void advance(unsigned clocks)
{SegaCDIO io={0};io.read_sector=read_sector;segacd_advance_io(&cd,clocks,&io);}

int main(void)
{
    SegaCDTOC toc={{{-150,0,150,0}},1,150};
    CHECK(segacd_init(&cd,bios,sizeof bios));CHECK(segacd_cdd_mount(&cd.drive,&toc));
    g_segacd_event_frame=10;
    write_port(0x34,0x31);write_port(0x35,0);
    write_port(0x37,4);command(3);
    g_segacd_event_frame=11;advance(2500000);
    g_segacd_event_frame=12;command(1);advance(1250);advance(1); /* stop executes, then the source follows */
    /* PCM: select channel 2 (control register), then key channel 0 on. */
    g_segacd_event_frame=13;
    CHECK(segacd_write8(&cd,SEGACD_SUB,0xFF0000u+2u*7u+1u,0xC2)==SEGACD_OK);
    CHECK(segacd_write8(&cd,SEGACD_SUB,0xFF0000u+2u*8u+1u,0xFE)==SEGACD_OK);
    CHECK(segacd_write8(&cd,SEGACD_SUB,0xFF8020u,0x12)==SEGACD_OK);
    CHECK(segacd_write8(&cd,SEGACD_SUB,0xFE0003u,0x5A)==SEGACD_OK);

    CHECK(query(10,10)==1); /* the drive packet itself executes at its deadline */
    const SegaCDDeviceEvent *e=find(SEGACD_EV_FADER,0);
    CHECK(e && e->b==0x3100 && e->frame==10);
    CHECK(query(10,11)>0);
    e=find(SEGACD_EV_CDD_COMMAND,3);CHECK(e && e->b==0x00002030u);
    CHECK(find(SEGACD_EV_CDD_STATUS,1)); /* SEEK -> PLAY */
    CHECK(find(SEGACD_EV_CDDA_TRANSPORT,1)); /* stopped -> playing */
    CHECK(query(12,12)>0);
    CHECK(find(SEGACD_EV_CDD_COMMAND,1)&&find(SEGACD_EV_CDD_STATUS,0)&&find(SEGACD_EV_CDDA_TRANSPORT,0));
    CHECK(query(13,13)==4);
    e=find(SEGACD_EV_PCM_WRITE,7);CHECK(e && e->b==0xC2);
    e=find(SEGACD_EV_PCM_WRITE,8);CHECK(e && e->b==0xFE);
    e=find(SEGACD_EV_COMM,0x20);CHECK(e && e->b==0x1200 && e->c==0);
    e=find(SEGACD_EV_BACKUP_WRITE,0);CHECK(e && e->b==1 && e->c==0x5A);
    char line[160];CHECK(segacd_device_event_format(e,line,sizeof line)>0 && strstr(line,"backup-write"));
    CHECK(query(14,UINT32_MAX)==0);

    /* Eviction keeps the newest window: fill past capacity and query both ends. */
    uint64_t recorded,evicted;segacd_device_events_totals(&recorded,&evicted);
    CHECK(!evicted);
    g_segacd_event_frame=20;
    for(uint32_t n=0;n<SEGACD_DEVICE_EVENTS;++n)segacd_device_event(SEGACD_EV_LEVEL,0,n,1,n);
    segacd_device_events_totals(&recorded,&evicted);
    CHECK(evicted==recorded-SEGACD_DEVICE_EVENTS && evicted>0);
    CHECK(query(10,13)==0 && query(20,20)==SEGACD_DEVICE_EVENTS);
    puts("Device event ring: drive, fader, CD-DA, PCM, comm and backup writes recorded by frame; newest window retained");
    return 0;
}
