#include "program_inputs.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int segacd_program_image_matches(const uint8_t *bytes,size_t size,const char *expected)
{
    static const char hex[]="0123456789abcdef";
    if(!bytes||!expected||strlen(expected)!=64)return 0;
    uint8_t raw[32];Sha256 state;sha_init(&state);sha_update(&state,bytes,size);sha_final(&state,raw);
    for(unsigned i=0;i<32;++i)if(expected[i*2]!=hex[raw[i]>>4]||expected[i*2+1]!=hex[raw[i]&15])return 0;
    return 1;
}
int segacd_program_bind_inputs(const SegaCDProgramImageBinding *bindings,size_t count,
    const uint8_t *bios,size_t bios_size,const char *directory)
{
    if(!bindings||!count||!bios)return 0;
    /* Qualify all bytes before publishing any module's instruction guards. */
    uint8_t **images=calloc(count,sizeof *images);
    if(!images)return 0;
    int valid=1;
    for(size_t n=0;n<count&&valid;++n){
        const SegaCDProgramImageBinding *entry=&bindings[n];
        if(!entry->name||!entry->bind_image||!entry->size||entry->size>0x1000000u){valid=0;break;}
        if(entry->size==bios_size&&segacd_program_image_matches(bios,bios_size,entry->sha256))continue;
        if(!directory||!directory[0]||strspn(entry->name,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=strlen(entry->name)){valid=0;break;}
        size_t length=strlen(directory)+strlen(entry->name)+8;
        char *path=malloc(length);if(!path){valid=0;break;}
        snprintf(path,length,"%s/%s.bin",directory,entry->name);
        FILE *file=fopen(path,"rb");free(path);
        images[n]=malloc(entry->size);
        if(!file||!images[n]){if(file)fclose(file);valid=0;break;}
        valid=fread(images[n],1,entry->size,file)==entry->size&&fgetc(file)==EOF&&!ferror(file);
        if(fclose(file))valid=0;
        if(valid)valid=segacd_program_image_matches(images[n],entry->size,entry->sha256);
        if(!valid)fprintf(stderr,"Program image qualification failed: %s\n",entry->name);
    }
    if(valid)for(size_t n=0;n<count;++n)
        if(!bindings[n].bind_image(images[n]?images[n]:bios,bindings[n].size)){valid=0;break;}
    for(size_t n=0;n<count;++n)free(images[n]);
    free(images);return valid;
}
