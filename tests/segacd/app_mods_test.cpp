/* Synthetic original files and guest storage; never retail inputs. */
#include "app_mods.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
static std::string reported;
extern "C" {
uint8_t g_ram[0x10000];
/* Isolate the hardware/video implementation; real runtime calls the machine
 * API. The transaction and SHA implementation below are the real mod core. */
int segacd_machine_immutable_bios(SegaCDMachine *m,int enabled)
{m->immutable_bios_qualified=(uint8_t)(enabled!=0);return 1;}
void genesis_preloaded_mod_report_error(const char *,const char *,const char *message)
{reported=message?message:"";}
}
static SegaCDMachine machine;
static uint8_t bios_hash[32],disc_hash[32];
static int rolled_back;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"line %d: %s (%s)\n",__LINE__,#x,segacd_mod_error());std::exit(1);}}while(0)
static std::vector<uint8_t> read_file(const std::filesystem::path& p)
{std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
static void original(const std::filesystem::path& p,const std::vector<uint8_t>& bytes)
{std::ofstream f(p,std::ios::binary);f.write((const char *)bytes.data(),bytes.size());CHECK(f.good());}
static int load(void *user,uint8_t *out,size_t size)
{auto bytes=read_file(*(std::filesystem::path *)user);if(bytes.size()!=size)return 0;std::memcpy(out,bytes.data(),size);return 1;}
static void fresh()
{
    segacd_mod_shutdown();std::memset(&machine,0,sizeof machine);std::memset(g_ram,0,sizeof g_ram);
    CHECK(segacd_mod_initialize("synthetic-cd",bios_hash,disc_hash));
    reported.clear();segacd_mod_owner("synthetic-mod","memory-plan");
    segacd_mod_bind_machine(&machine);
}
static int fail_hook(void *,const char *){return 0;}
static void finished(void *,int committed){rolled_back=!committed;}
int main(int argc,char **argv)
{
    if(argc!=2)return 2;
    auto root=std::filesystem::u8path(argv[1]);std::filesystem::create_directories(root);
    auto bios_path=root/"synthetic-bios.bin",disc_path=root/"synthetic-disc.bin";
    std::vector<uint8_t> bios(256),disc(64);
    for(size_t i=0;i<bios.size();++i)bios[i]=(uint8_t)(i*73u+19u);
    for(size_t i=0;i<disc.size();++i)disc[i]=(uint8_t)(i*29u+7u);
    original(bios_path,bios);original(disc_path,disc);
    CHECK(rmod_sha256_bytes(bios.data(),bios.size(),bios_hash));
    CHECK(rmod_sha256_bytes(disc.data(),disc.size(),disc_hash));
    uint8_t zero=0,value=0x6a,fingerprint[32]={0};
    fresh();
    rmod_patch ram[]={{"main-ram",8,&zero,&value,1},{"prg-ram",8,&zero,&value,1},
                      {"word-ram",8,&zero,&value,1},{"z80-ram",8,&zero,&value,1}};
    CHECK(segacd_mod_apply("four-ram-spaces",ram,4,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(g_ram[8]==value&&machine.devices.prg[8]==value&&machine.devices.word[8]==value&&machine.bus.z80_ram[8]==value);
    CHECK(std::memcmp(fingerprint,std::vector<uint8_t>(32).data(),32));
    std::puts("RAM writes and plan fingerprint PASS");
    rmod_patch later={"main-ram",9,&zero,&value,1};
    CHECK(segacd_mod_apply("later-runtime-batch",&later,1,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(g_ram[9]==value);
    CHECK(!segacd_mod_apply("stale-runtime-guard",&later,1,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(g_ram[9]==value&&std::strstr(segacd_mod_error(),"Expected-byte"));
    std::puts("Repeated runtime batches retain expected-byte guards PASS");
    fresh();rmod_hook hook={"forced-hook-failure"};rolled_back=0;
    CHECK(!segacd_mod_apply("rollback",ram,4,&hook,1,fail_hook,finished,nullptr,fingerprint));
    CHECK(rolled_back&&!g_ram[8]&&!machine.devices.prg[8]&&!machine.devices.word[8]&&!machine.bus.z80_ram[8]);
    std::puts("Transactional rollback PASS");
    fresh();std::memcpy(machine.devices.bios,bios.data(),bios.size());
    machine.immutable_bios_qualified=1;
    segacd_mod_program("demo",0,0xff0000,(uint32_t)disc.size(),load,&disc_path);
    uint8_t bios_value=bios[8]^0x55,disc_value=disc[4]^0x55;
    rmod_patch images[]={{"bios",8,&bios[8],&bios_value,1},{"program.demo",4,&disc[4],&disc_value,1}};
    CHECK(segacd_mod_apply("image-overlays",images,2,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(machine.devices.bios[8]==bios_value&&!machine.immutable_bios_qualified);
    std::memcpy(g_ram,disc.data(),disc.size());machine.coordinator.cpu[0].state.regs.PC=0xff0002;
    CHECK(machine.coordinator.host_advance);machine.coordinator.host_advance(&machine,0);
    CHECK(g_ram[4]==disc_value);
    std::puts("Loaded BIOS/program data patches PASS");
    auto observer=machine.coordinator.host_advance;
    rmod_patch later_image_batch={"word-ram",24,&zero,&value,1};
    CHECK(segacd_mod_apply("later-batch-with-program-overlay",&later_image_batch,1,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(machine.coordinator.host_advance==observer&&machine.devices.word[24]==value);
    machine.coordinator.cpu[0].state.regs.PC=0;observer(&machine,0);
    reported.clear();g_ram[10]^=0x0f; /* the program's own data changes while resident */
    machine.coordinator.cpu[0].state.regs.PC=0xff0002;observer(&machine,0);
    CHECK(g_ram[4]==disc_value&&reported.empty());
    std::puts("Re-entry keeps the mod's own applied bytes PASS");
    uint8_t later_value=disc[6]^0x33;
    rmod_patch resident={"program.demo",6,&disc[6],&later_value,1};
    CHECK(segacd_mod_apply("later-program-batch",&resident,1,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(g_ram[6]==disc[6]);
    machine.coordinator.cpu[0].state.regs.PC=0;observer(&machine,0);
    machine.coordinator.cpu[0].state.regs.PC=0xff0002;observer(&machine,0);
    CHECK(g_ram[6]==later_value&&g_ram[4]==disc_value&&reported.empty());
    std::puts("Later program batch reaches the resident copy at re-entry PASS");
    machine.coordinator.cpu[0].state.regs.PC=0;observer(&machine,0);
    std::memcpy(g_ram,disc.data(),disc.size());g_ram[4]^=1;
    reported.clear();machine.coordinator.cpu[0].state.regs.PC=0xff0002;
    observer(&machine,0);
    CHECK(g_ram[4]!=(uint8_t)disc_value&&reported.find("Expected-byte")!=std::string::npos);
    std::puts("Automatic loaded-program guard refusal is visible PASS");
    std::memcpy(g_ram,disc.data(),disc.size());g_ram[4]^=1;uint8_t changed=g_ram[4];
    CHECK(!segacd_mod_program_loaded("demo",g_ram,disc.size()));CHECK(g_ram[4]==changed);
    std::puts("Load-time expected-byte refusal PASS");
    fresh();uint8_t wrong=1;
    rmod_patch bad={"main-ram",8,&wrong,&value,1};
    CHECK(!segacd_mod_apply("wrong-guard",&bad,1,nullptr,0,nullptr,nullptr,nullptr,fingerprint));CHECK(!g_ram[8]);
    rmod_patch conflict[]={{"ram",8,&zero,&value,1},{"main-ram",8,&zero,&wrong,1}};
    CHECK(!segacd_mod_apply("overlapping-patches-in-one-batch",conflict,2,nullptr,0,nullptr,nullptr,nullptr,fingerprint));
    CHECK(!g_ram[8]&&std::strstr(segacd_mod_error(),"Overlapping"));
    CHECK(reported.find("Overlapping")!=std::string::npos);
    std::puts("Wrong guard and overlapping patches in one batch refused PASS");
    CHECK(read_file(bios_path)==bios&&read_file(disc_path)==disc);
    std::puts("Original files unchanged after RAM/image run PASS");
    segacd_mod_shutdown();return 0;
}
