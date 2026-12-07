#include "program_inputs.h"
#include "sha256.h"
#include <string.h>

int segacd_program_image_matches(const uint8_t *bytes,size_t size,const char *expected)
{
    static const char hex[]="0123456789abcdef";
    if(!bytes||!expected||strlen(expected)!=64)return 0;
    uint8_t raw[32];Sha256 state;sha_init(&state);sha_update(&state,bytes,size);sha_final(&state,raw);
    for(unsigned i=0;i<32;++i)if(expected[i*2]!=hex[raw[i]>>4]||expected[i*2+1]!=hex[raw[i]&15])return 0;
    return 1;
}
