/* Rebuild the existing synthetic fixtures with the pinned shared emitter.
 * No decoder/instruction semantics or generated output is maintained here. */
#include "z80_codegen.h"
#include <stdio.h>
#include <stdint.h>

static uint32_t crc32(const uint8_t *bytes,size_t size)
{
    uint32_t crc=0xffffffffu;
    for(size_t n=0;n<size;++n){crc^=bytes[n];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}
    return crc^0xffffffffu;
}
static int generate(const char *directory,const char *prefix,const uint8_t *bytes,size_t size)
{
    char path[4096];
    int n=snprintf(path,sizeof path,"%s/%s_step.h",directory,prefix);
    if(n<0||(size_t)n>=sizeof path)return 0;
    FILE *header=fopen(path,"w");if(!header)return 0;
    fprintf(header,"/* Generated synthetic fixture; do not commit. */\n#pragma once\n#include <stdint.h>\n#include <sms_runtime.h>\n#include <z80_ops.h>\nextern const uint32_t %s_code_crc32,%s_code_size;\nvoid %s_step(void);\n",prefix,prefix,prefix);
    if(fclose(header))return 0;
    n=snprintf(path,sizeof path,"%s/%s_step.c",directory,prefix);
    if(n<0||(size_t)n>=sizeof path)return 0;
    char scratch_path[4096];
    n=snprintf(scratch_path,sizeof scratch_path,"%s/%s_emit.tmp",directory,prefix);
    if(n<0||(size_t)n>=sizeof scratch_path)return 0;
    FILE *output=fopen(path,"w"),*scratch=fopen(scratch_path,"w+b");
    if(!output||!scratch){if(output)fclose(output);if(scratch)fclose(scratch);return 0;}
    fprintf(output,"/* Generated synthetic fixture; do not commit. */\n#include \"%s_step.h\"\nconst uint32_t %s_code_crc32=0x%08Xu,%s_code_size=%uu;\nvoid %s_step(void){Z80State *s=&g_z80;switch(s->pc){\n",prefix,prefix,crc32(bytes,size),prefix,(unsigned)size,prefix);
    for(size_t pc=0;pc<size;++pc){
        Z80Insn instruction;unsigned length=z80_decode(bytes+pc,size-pc,(uint16_t)pc,&instruction);
        if(!length)continue;
        fprintf(output,"case 0x%04X:{if(",(unsigned)pc);
        for(unsigned b=0;b<length;++b)
            fprintf(output,"%ssms_read8(0x%04X)==0x%02X",b?"&&":"",(unsigned)(pc+b),bytes[pc+b]);
        fputs("){\n",output);
        if(z80_emit_step_body_with_scratch(output,scratch,&instruction,(uint16_t)pc)!=Z80_EMIT_OK){fclose(output);fclose(scratch);remove(scratch_path);return 0;}
        fprintf(output,"return;}sms_dispatch_miss(0x%04X);return;}\n",(unsigned)pc);
    }
    fputs("default:sms_dispatch_miss(s->pc);return;}}\n",output);
    int failed=ferror(output);if(fclose(output))failed=1;if(fclose(scratch))failed=1;
    if(remove(scratch_path))failed=1;
    return !failed;
}
int main(int argc,char **argv)
{
    static const uint8_t ldi[]={0xed,0xa0,0,0};
    static const uint8_t control[]={0xfb,0x76,0xdb,1,0xd3,1,0,0};
    return argc!=2||!generate(argv[1],"proof_ldi",ldi,sizeof ldi)||
        !generate(argv[1],"proof_control",control,sizeof control);
}
