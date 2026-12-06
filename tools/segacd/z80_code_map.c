/* Build-time decoding only. Uses the pinned shared frontend, never a second
 * instruction decoder. Input and decoded bytes remain private build data. */
#include "z80_decoder.h"
#include <stdio.h>

int main(int argc,char **argv)
{
    unsigned char ram[8192];
    if(argc!=2)return 2;
    FILE *input=fopen(argv[1],"rb");
    if(!input)return 2;
    int valid=fread(ram,1,sizeof ram,input)==sizeof ram&&fgetc(input)==EOF&&!ferror(input);
    if(fclose(input)||!valid)return 2;
    puts("pc\tlength\tflow\thas_target\ttarget\thalt\tillegal\tbytes\ttext");
    for(unsigned pc=0;pc<0x4000;++pc){
        unsigned char bytes[4];Z80Insn instruction;
        for(unsigned i=0;i<4;++i)bytes[i]=ram[(pc+i)&8191u];
        if(!z80_decode(bytes,sizeof bytes,(uint16_t)pc,&instruction)||
           !instruction.length||instruction.length>4)return 2;
        printf("%u\t%u\t%u\t%u\t%u\t%u\t%u\t",pc,instruction.length,
               (unsigned)instruction.cf,(unsigned)instruction.has_target,
               instruction.target,(unsigned)instruction.is_halt,(unsigned)instruction.illegal);
        for(unsigned i=0;i<instruction.length;++i)printf("%02X",bytes[i]);
        printf("\t%s\n",instruction.text);
    }
    return ferror(stdout)?2:0;
}
