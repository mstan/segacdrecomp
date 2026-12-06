#include "original_inputs.h"
#include "app_mods.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <exception>

namespace {
using Bytes=std::vector<uint8_t>;
std::vector<const M68kStepModule *> modules[2];
SegaCDNativeProgram prepared{};
struct Inputs {
    const uint8_t *bios;
    size_t bios_size;
    SegaCDImage *archive;
};
Inputs mod_inputs{};
bool load(Inputs& in,const SegaCDOriginalSource& s,Bytes& out,unsigned depth=0)
{
    if(depth>8||!s.bytes||s.bytes>0x1000000u)return false;
    out.resize(s.bytes);
    switch(s.kind){
    case SEGACD_SOURCE_BIOS:
        if(s.offset>in.bios_size||s.bytes>in.bios_size-s.offset)return false;
        std::memcpy(out.data(),in.bios+s.offset,s.bytes);return true;
    case SEGACD_SOURCE_FILE:{
        /* Qualified file extents come from the one shared extractor at build
         * time. No second filesystem parser or extracted player file. */
        size_t copied=0,position=s.offset;uint8_t raw[2352];
        while(copied<out.size()){
            size_t lba=position/2048u,within=position%2048u;
            size_t bytes=out.size()-copied;if(bytes>2048u-within)bytes=2048u-within;
            if(lba>INT32_MAX||!segacd_image_read(in.archive,static_cast<int32_t>(lba),raw)||raw[15]!=1)return false;
            std::memcpy(out.data()+copied,raw+16u+within,bytes);copied+=bytes;position+=bytes;
        }
        return true;
    }
    case SEGACD_SOURCE_SECTORS:{
        size_t offset=0;uint8_t raw[2352];
        for(size_t n=0;n<s.segment_count;++n){const auto& part=s.segments[n];
            if(part.offset>sizeof raw||part.bytes>sizeof raw-part.offset||
               part.bytes>out.size()-offset||
               !segacd_image_read(in.archive,part.lba,raw))return false;
            std::memcpy(out.data()+offset,raw+part.offset,part.bytes);offset+=part.bytes;
        }
        return offset==out.size();
    }
    case SEGACD_SOURCE_VECTOR:{
        Bytes first,second;
        if(!s.first||!s.second||!load(in,*s.first,first,depth+1)||
           !load(in,*s.second,second,depth+1)||first.size()!=2||out.size()!=6||
           s.offset>second.size()||4>second.size()-s.offset)return false;
        std::memcpy(out.data(),first.data(),2);
        std::memcpy(out.data()+2,second.data()+s.offset,4);return true;
    }
    default:return false;
    }
}
int mod_image(void *source,uint8_t *out,size_t size)
{
    Bytes image;
    const auto *binding=(const SegaCDOriginalBinding *)source;
    if(!binding||!load(mod_inputs,*binding->source,image)||image.size()!=size||
       !segacd_program_image_matches(image.data(),image.size(),binding->image->sha256))return 0;
    std::memcpy(out,image.data(),size);return 1;
}
}
extern "C" int segacd_program_bind_original(const SegaCDOriginalBinding *bindings,size_t count,
    const uint8_t *bios,size_t bios_size,SegaCDImage *image,void (*z80_step)(void))
{
    if(!bindings||!count||count>4096||!bios)return 0;
    try{
        Inputs in{bios,bios_size,image};
        mod_inputs=in;
        std::vector<Bytes> bytes(count);size_t unavailable=0;
        /* Qualify the complete selected set before publishing any guards. */
        for(size_t n=0;n<count;++n){const auto& entry=bindings[n];
            if(!entry.source||!entry.image||!entry.module||entry.cpu>1)return 0;
            if(entry.source->kind==SEGACD_SOURCE_UNAVAILABLE){++unavailable;continue;}
            if(!load(in,*entry.source,bytes[n])||bytes[n].size()!=entry.image->size||
               !segacd_program_image_matches(bytes[n].data(),bytes[n].size(),entry.image->sha256)){
                std::fprintf(stderr,"Original-input binding failed: %s\n",entry.image->name);return 0;
            }
        }
        modules[0].clear();modules[1].clear();
        for(size_t n=0;n<count;++n){const auto& entry=bindings[n];
            if(bytes[n].empty())continue;
            if(!entry.image->bind_image(bytes[n].data(),bytes[n].size()))return 0;
            if(entry.source->kind!=SEGACD_SOURCE_BIOS)
                segacd_mod_program(entry.image->name,entry.cpu,entry.module->image_base,
                    entry.image->size,mod_image,(void *)&entry);
            modules[entry.cpu].push_back(entry.module);
        }
        prepared={modules[0].data(),modules[1].data(),modules[0].size(),modules[1].size(),z80_step};
        std::fprintf(stdout,"Original-input bindings=%zu diagnostic-only images=%zu (counted fallback)\n",
            count-unavailable,unavailable);
        return 1;
    }catch(const std::exception& error){
        std::fprintf(stderr,"Original-input preparation: %s\n",error.what());return 0;
    }catch(...){std::fprintf(stderr,"Original-input preparation failed\n");return 0;}
}
extern "C" const SegaCDNativeProgram *segacd_program_bound(void){return &prepared;}
