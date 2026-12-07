#include "app_mods.h"
#include "preloaded_mods.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>
extern "C" { extern uint8_t g_ram[0x10000]; }
namespace {
using Bytes=std::vector<uint8_t>;
struct Program {
    unsigned cpu=0;uint32_t base=0;size_t size=0;
    SegaCDModImageLoader loader=nullptr;void *user=nullptr;
    /* applied: the bytes this session last committed to the loaded copy. */
    Bytes original,patched,applied;uint8_t *live=nullptr;bool inside=false;
};
struct Session {
    std::string game,identity,error,plan;
    rmod_context *runtime=rmod_create();
    SegaCDMachine *machine=nullptr;
    std::map<std::string,Program> programs;
    std::vector<std::pair<std::string,std::string>> owners;
    std::thread::id owner=std::this_thread::get_id();
    SegaCDModHook hook=nullptr;SegaCDModFinish finish=nullptr;void *hook_user=nullptr;
    void (*advance)(void *,uint64_t)=nullptr;
    bool busy=false;
    ~Session(){rmod_destroy(runtime);}
};
std::unique_ptr<Session> session;
void observe(void *,uint64_t);
void refuse(Session& s,const std::string& message) {
    s.error=message;std::fprintf(stderr,"Mod not applied: %s\n",s.error.c_str());
    for(const auto& owner:s.owners)
        genesis_preloaded_mod_report_error(owner.first.c_str(),owner.second.c_str(),s.error.c_str());
}
uint8_t *region(Session& s,const char *name,uint64_t at,size_t n) {
    if(!s.machine||!name)return nullptr;
    uint8_t *data=nullptr;size_t size=0;
    auto& m=*s.machine;
    if(!std::strcmp(name,"ram")||!std::strcmp(name,"main-ram")){data=g_ram;size=sizeof g_ram;}
    else if(!std::strcmp(name,"prg-ram")){data=m.devices.prg;size=sizeof m.devices.prg;}
    else if(!std::strcmp(name,"word-ram")){data=m.devices.word;size=sizeof m.devices.word;}
    else if(!std::strcmp(name,"z80-ram")){data=m.bus.z80_ram;size=sizeof m.bus.z80_ram;}
    else if(!std::strcmp(name,"bios")){data=m.devices.bios;size=sizeof m.devices.bios;}
    else if(!std::strncmp(name,"program.",8)) {
        auto it=s.programs.find(name+8);if(it==s.programs.end())return nullptr;
        auto& p=it->second;
        if(p.patched.empty()){
            p.original.resize(p.size);
            if(!p.loader||!p.loader(p.user,p.original.data(),p.original.size())){p.original.clear();return nullptr;}
            p.patched=p.original;
        }
        data=p.live?p.live:p.patched.data();size=p.size;
    }
    return data&&at<=size&&n<=size-at?data+(size_t)at:nullptr;
}
int begin(void *user) {
    auto& s=*(Session *)user;
    if(s.busy||s.owner!=std::this_thread::get_id()||!s.machine||
       s.machine->coordinator.busy[0]||s.machine->coordinator.busy[1]||s.machine->z80.in_step)return 0;
    s.busy=true;return 1;
}
int read(void *u,const char *space,uint64_t at,uint8_t *out,size_t n) {
    auto *p=region(*(Session *)u,space,at,n);if(!p)return 0;std::memcpy(out,p,n);return 1;
}
int write(void *u,const char *space,uint64_t at,const uint8_t *in,size_t n) {
    auto& s=*(Session *)u;auto *p=region(s,space,at,n);if(!p)return 0;
    // Any mod byte may be code: native bodies are re-proved before reuse.
    std::memcpy(p,in,n);segacd_native_invalidate();return 1;
}
int hook(void *u,const char *id){auto& s=*(Session *)u;return s.hook?s.hook(s.hook_user,id):0;}
void finish(void *u,int committed){auto& s=*(Session *)u;if(s.finish)s.finish(s.hook_user,committed);s.busy=false;}
int apply(Session& s,const rmod_patch *p,size_t n,const rmod_hook *h,size_t hn,uint8_t out[32]) {
    if(n>4096||(n&&!p)){s.error="Invalid mod patch batch.";return 0;}
    std::vector<rmod_patch> normalized;
    for(size_t i=0;i<n;++i){normalized.push_back(p[i]);
        if(p[i].space&&!std::strcmp(p[i].space,"ram"))normalized.back().space="main-ram";}
    uint8_t hash[32];char hex[65];static const char digits[]="0123456789abcdef";
    if(!rmod_sha256_bytes(s.plan.data(),s.plan.size(),hash))return 0;
    for(unsigned i=0;i<32;++i){hex[2*i]=digits[hash[i]>>4];hex[2*i+1]=digits[hash[i]&15];}hex[64]=0;
    rmod_engine engine{&s,s.game.c_str(),s.identity.c_str(),begin,read,write,hook,finish};
    int result=rmod_bind_plan(s.runtime,s.game.c_str(),s.identity.c_str(),hex)?
        rmod_apply(s.runtime,normalized.data(),n,h,hn,&engine,out):0;
    s.error=rmod_error(s.runtime);
    if(result!=1)refuse(s,s.error);
    // Direct bounded byte writes cannot fail during restoration. A negative
    // core result remains loud instead of continuing with corrupted memory.
    if(result<0){std::fputs("Mod rollback could not restore memory\n",stderr);std::abort();}
    return result;
}
uint8_t *loaded(Session& s,Program& p) {
    if(p.cpu==1&&p.base<=sizeof s.machine->devices.prg&&p.size<=sizeof s.machine->devices.prg-p.base)
        return s.machine->devices.prg+p.base;
    if(p.cpu==0&&p.base>=0xff0000&&p.base<=0x1000000&&p.size<=sizeof g_ram-(p.base-0xff0000))return g_ram+p.base-0xff0000;
    if(p.cpu==0&&p.base>=0x200000&&p.base<=0x240000&&!(s.machine->devices.memory_mode&4)&&
       p.size<=sizeof s.machine->devices.word-(p.base-0x200000))return s.machine->devices.word+p.base-0x200000;
    return nullptr;
}
/* Every byte this session changed in the loaded copy is still its applied
 * value. Bytes the game itself owns elsewhere in the image are not claims. */
bool holds_applied(const Program& p,const uint8_t *bytes) {
    if(p.applied.size()!=p.size)return false;
    for(size_t i=0;i<p.size;++i)if(p.applied[i]!=p.original[i]&&bytes[i]!=p.applied[i])return false;
    return true;
}
/* Move a loaded copy from `base` to the plan's bytes through the ordinary
 * guarded transaction; `base` supplies every expected byte. */
int transition(Session& s,const std::string& name,Program& p,uint8_t *bytes,const Bytes& base) {
    std::string space="program."+name;std::vector<rmod_patch> changes;
    for(size_t at=0;at<p.size;){if(base[at]==p.patched[at]){++at;continue;}size_t first=at++;
        while(at<p.size&&base[at]!=p.patched[at])++at;
        changes.push_back({space.c_str(),first,base.data()+first,p.patched.data()+first,at-first});
    }
    p.live=bytes;uint8_t fingerprint[32];int result=changes.empty()?1:apply(s,changes.data(),changes.size(),nullptr,0,fingerprint);p.live=nullptr;
    if(result==1)p.applied=p.patched;
    return result;
}
void observe(void *user,uint64_t clock) {
    if(!session)return;auto& s=*session;
    if(s.advance)s.advance(user,clock);
    if(s.busy||s.machine->coordinator.busy[0]||s.machine->coordinator.busy[1]||s.machine->z80.in_step)return;
    for(auto& item:s.programs){auto& p=item.second;
        if(p.patched.empty()||(p.patched==p.original&&(p.applied.empty()||p.applied==p.original)))continue;
        uint32_t pc=s.machine->coordinator.cpu[p.cpu].state.regs.PC;
        bool inside=pc>=p.base&&uint64_t(pc)-p.base<p.size;
        if(inside&&!p.inside){auto *bytes=loaded(s,p);
            if(!bytes)refuse(s,"The loaded program needs an explicit mod load notification.");
            else if(!std::memcmp(bytes,p.original.data(),p.size))
                segacd_mod_program_loaded(item.first.c_str(),bytes,p.size);
            else if(holds_applied(p,bytes)) {
                /* Re-entry into the copy this session already patched: its
                 * own bytes are valid. A later batch's changes are applied
                 * now, guarded by the bytes the previous batch left. */
                if(p.applied!=p.patched)transition(s,item.first,p,bytes,p.applied);
            }
            else refuse(s,"Expected-byte guard failed for the loaded program.");
        }
        p.inside=inside;
    }
}
}
extern "C" int segacd_mod_initialize(const char *game,const uint8_t bios[32],const uint8_t disc[32]) {
    segacd_mod_shutdown();if(!game||!*game||!bios)return 0;
    session=std::make_unique<Session>();auto& s=*session;if(!s.runtime){session.reset();return 0;}
    uint8_t inputs[64]={0},hash[32];std::memcpy(inputs,bios,32);if(disc)std::memcpy(inputs+32,disc,32);
    if(!rmod_sha256_bytes(inputs,sizeof inputs,hash))return 0;
    s.game=game;static const char hex[]="0123456789abcdef";
    for(uint8_t byte:hash){s.identity+=hex[byte>>4];s.identity+=hex[byte&15];}return 1;
}
extern "C" const char *segacd_mod_game_id(const char *name) {
    static std::string id;id=name?name:"";const std::string suffix="-settings.ini";
    if(id.size()>suffix.size()&&id.compare(id.size()-suffix.size(),suffix.size(),suffix)==0)id.resize(id.size()-suffix.size());
    for(char& c:id)if(!std::isalnum((unsigned char)c)&&c!='_'&&c!='-'&&c!='.')c='-';
    return id.c_str();
}
extern "C" const char *segacd_mod_identity(void){return session?session->identity.c_str():"";}
extern "C" void segacd_mod_bind_machine(SegaCDMachine *m){if(session)session->machine=m;}
extern "C" void segacd_mod_owner(const char *package,const char *feature) {
    if(session&&package&&*package&&feature&&*feature&&session->owners.size()<4096)
        session->owners.emplace_back(package,feature);
}
extern "C" void segacd_mod_program(const char *name,unsigned cpu,uint32_t base,size_t n,SegaCDModImageLoader load,void *u) {
    if(!session||!name||!n||n>0x1000000||cpu>1)return;
    Program p;p.cpu=cpu;p.base=base;p.size=n;p.loader=load;p.user=u;session->programs.emplace(name,std::move(p));
}
extern "C" int segacd_mod_apply(const char *plan,const rmod_patch *p,size_t n,const rmod_hook *h,size_t hn,
    SegaCDModHook callback,SegaCDModFinish end,void *u,uint8_t out[32]) {
    if(!session||!plan||!out)return 0;auto& s=*session;
    if(s.owner!=std::this_thread::get_id())return 0;
    if(s.busy){refuse(s,"A mod transaction is already active.");return 0;}
    s.plan=plan;s.hook=callback;s.finish=end;s.hook_user=u;
    int result=apply(s,p,n,h,hn,out);
    /* Hook activation belongs to this batch, not a later program load. */
    s.hook=nullptr;s.finish=nullptr;s.hook_user=nullptr;
    if(result==1&&s.machine->coordinator.host_advance!=observe){
        for(const auto& item:s.programs)if(!item.second.patched.empty()&&item.second.patched!=item.second.original){
            s.advance=s.machine->coordinator.host_advance;s.machine->coordinator.host_advance=observe;break;
        }
    }
    return result;
}
extern "C" int segacd_mod_program_loaded(const char *name,uint8_t *bytes,size_t n) {
    if(!session||!name||!bytes)return 0;auto& s=*session;auto it=s.programs.find(name);
    if(it==s.programs.end())return 0;auto& p=it->second;
    if(n!=p.size||p.patched.empty())return 0;
    /* A load notification names a fresh original copy. */
    p.applied.clear();
    return transition(s,it->first,p,bytes,p.original);
}
extern "C" const char *segacd_mod_error(void){return session?session->error.c_str():"Mods are unavailable.";}
extern "C" void segacd_mod_shutdown(void) {
    if(session&&session->busy){session->error="A mod transaction is still active.";return;}
    if(session&&session->machine&&session->machine->coordinator.host_advance==observe)
        session->machine->coordinator.host_advance=session->advance;
    session.reset();
}
