#ifndef SEGACD_MISS_STATS_H
#define SEGACD_MISS_STATS_H
#include <stdint.h>
#include <stdio.h>
enum { SEGACD_MISS_SITE_CAPACITY=1024 };
typedef struct {uint32_t pc;uint64_t count;} SegaCDMissSite;
typedef struct {
    uint64_t total,unlisted;
    unsigned used;
    SegaCDMissSite sites[SEGACD_MISS_SITE_CAPACITY];
} SegaCDMissStats;
/* Diagnostic storage is bounded. Aggregate counts continue if the site table
 * fills; the report explicitly says when retained per-site counts stop. */
static inline void segacd_miss_record(SegaCDMissStats *s,uint32_t pc)
{
    ++s->total;
    if(s->used==SEGACD_MISS_SITE_CAPACITY){++s->unlisted;return;}
    unsigned index=(pc*2654435761u)&(SEGACD_MISS_SITE_CAPACITY-1u);
    while(s->sites[index].count&&s->sites[index].pc!=pc)
        index=(index+1u)&(SEGACD_MISS_SITE_CAPACITY-1u);
    if(!s->sites[index].count){s->sites[index].pc=pc;++s->used;}
    ++s->sites[index].count;
}
static inline void segacd_miss_report(FILE *out,const char *cpu,const SegaCDMissStats *s)
{
    for(unsigned n=0;n<SEGACD_MISS_SITE_CAPACITY;++n)if(s->sites[n].count)
        fprintf(out,"CPU %s missed_site=%06X count=%llu\n",cpu,s->sites[n].pc,
            (unsigned long long)s->sites[n].count);
    if(s->unlisted)fprintf(out,"CPU %s additional_misses_unlisted=%llu retained_site_limit=%u\n",
        cpu,(unsigned long long)s->unlisted,SEGACD_MISS_SITE_CAPACITY);
}
#endif
