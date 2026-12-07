/* The standard engine launcher owns the window and real Play action. */
#include "app_frontend.h"
#include "app_launcher.h"
#include "app_config.h"
#include "input_map.h"
#include "presentation.h"
#include "backup.h"
#include "app_import.h"
#include "preloaded_mods.h"
#include "app_mods.h"
#include "segacd_primary_input.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>
static const SegaCDAppTitle *active;
static const uint8_t segacd_primary_sha256[][32]=SEGACD_PRIMARY_SHA256;
static char library_bios[4096],library_disc[4096];
static void show_error(const char *prefix,const char *message)
{
    fprintf(stderr,"%s%s\n",prefix,message);
    /* Scripted hidden runs retain the same error text without opening a
     * desktop dialog. Interactive failures are attached to this app's window. */
    if(!SDL_getenv("LNG_TEST_HIDDEN"))
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,active->name,message,SDL_GetKeyboardFocus());
}
static void launcher_error(const char *message){show_error("Disc preparation: ",message);}
/* The disc's own system header (sector 0, offset 0x1F0) names its regions. */
static void disc_region(SegaCDImage *image,char *out,size_t capacity)
{
    uint8_t raw[2352];
    if(!segacd_image_read(image,0,raw)||memcmp(raw+16,"SEGADISCSYSTEM",14))return;
    const uint8_t *code=raw+16+0x1f0;int j=0,u=0,e=0;
    for(int i=0;i<3;++i){j|=code[i]=='J';u|=code[i]=='U';e|=code[i]=='E';}
    const char *name=j+u+e>1?"Multi":u?"NTSC-U":j?"NTSC-J":e?"PAL":NULL;
    if(name)snprintf(out,capacity,"%s",name);
}
static int save_pick(const char *file,const char *path)
{
    char line[4098];
    if(!path||!*path)return 1;
    int length=snprintf(line,sizeof line,"%s\n",path);
    return length>0&&(size_t)length<sizeof line&&
        segacd_atomic_file_store(file,line,(size_t)length);
}
static int persist_setup(void *ctx,const char *disc,const char *bios)
{
    (void)ctx;
    return save_pick(library_bios,active->requires_disc?bios:disc)&&
        (!active->requires_disc||save_pick(library_disc,disc))?0:-1;
}
static int verify_bios(const char *path,RecompLauncherCBiosVerify *out)
{
    uint8_t data[SEGACD_BIOS_BYTES];memset(out,0,sizeof *out);
    SDL_RWops *f=SDL_RWFromFile(path,"rb");
    if(f){out->ok=SDL_RWsize(f)==sizeof data&&SDL_RWread(f,data,sizeof data,1)==1&&active->accept_bios(data,sizeof data);SDL_RWclose(f);}
    snprintf(out->detail,sizeof out->detail,"%s",out->ok?"Supported original BIOS":"Select the original BIOS supported by this build");
    return out->ok;
}
static int verify_disc(const char *path,RecompLauncherCDiscVerify *out)
{
    char error[512]={0};memset(out,0,sizeof *out);
    if(!active->requires_disc){
        RecompLauncherCBiosVerify bios;
        out->iso_ok=verify_bios(path,&bios);out->verdict=out->iso_ok?1:3;
        return 1;
    }
    char prepared[4096];const char *extension=strrchr(path,'.');
    if(extension&&!SDL_strcasecmp(extension,".cue")){
        if(!segacd_app_import_disc(path,prepared,sizeof prepared,error,sizeof error,NULL,NULL)){
            launcher_error(error);out->verdict=3;return 1;
        }
        path=prepared;
    }
    SegaCDImage *image=segacd_image_open_expected(path,NULL,error,sizeof error);
    if(image){
        out->iso_ok=active->accept_disc(segacd_image_sha256(image));
        disc_region(image,out->region,sizeof out->region);
        segacd_image_close(image);
    }
    out->verdict=out->iso_ok?1:3;
    if(!image&&error[0])launcher_error(error);
    return 1; /* A filled refusal is handled; never synthesize a success. */
}
int segacd_app_launch(const SegaCDAppTitle *title,const char *settings_path,
    const char *bios,const char *disc,char *selected_bios,size_t bios_capacity,
    char *selected_disc,size_t disc_capacity)
{
    static const char *const discs[]={"*.sgcd","*.cue"};
    static const char *const firmware[]={"*.bin","*.rom"};
    active=title;
    app_config_set_video_default(title->view_create?"fit":"off");
    app_config_defaults();input_map_init_defaults();app_config_load(settings_path);
    segacd_presentation_import_settings(settings_path);
    genesis_preloaded_mod_initialize(settings_path,segacd_mod_game_id(title->settings_name));
    char remembered_bios[512]={0},remembered_disc[4096]={0};
    char library[4096];if(!segacd_app_library_directory(library,sizeof library))return -1;
    int b=snprintf(library_bios,sizeof library_bios,"%sbios.cfg",library);
    int d=snprintf(library_disc,sizeof library_disc,"%s%s.disc",library,title->settings_name);
    if(b<0||(size_t)b>=sizeof library_bios||d<0||(size_t)d>=sizeof library_disc)return -1;
    if(!bios&&rom_cfg_read(library_bios,remembered_bios,sizeof remembered_bios))bios=remembered_bios;
    if(!disc&&rom_cfg_read(library_disc,remembered_disc,sizeof remembered_disc))disc=remembered_disc;
    if(!title->requires_disc)disc=bios;
    RecompLauncherCSettings settings;genesis_app_launcher_settings(&settings);
    settings.fullscreen=0;
    if(bios)snprintf(settings.bios_path,sizeof settings.bios_path,"%s",bios);
    RecompLauncherCGameInfo game={0};
    game.name=title->name;game.platform="SEGA CD";
    game.num_players=1;game.rom_noun=title->requires_disc?"Disc":"BIOS";
    game.has_bios=title->requires_disc;
    game.bios_name="Sega CD BIOS";game.bios_verify=verify_bios;
    game.bios_patterns=firmware;game.num_bios_patterns=2;
    game.bios_filter_desc="Original Sega CD BIOS";
    game.rom_patterns=discs;game.num_rom_patterns=2;game.rom_filter_desc="Original Sega CD CUE/BIN set or SGCD image";
    if(!title->requires_disc){game.rom_patterns=firmware;game.num_rom_patterns=2;game.rom_filter_desc="Original Sega CD BIOS";}
    game.disc_verify=verify_disc;game.host_persists_paths=1;
    game.rom_cache_path=title->requires_disc?library_disc:library_bios;
    game.persist_setup=persist_setup;
    /* system_media_title selects the NAND/system-import dashboard. Disc and
     * BIOS titles use the ordinary image picker and cover-art card instead. */
    game.setup_wizard_supported=0;
    game.mods=app_config_machine_mods_supported(title->view_create!=NULL,0,0,0,settings_path);
    game.known_sha256=segacd_primary_sha256;game.num_known_sha256=1;
    game.config_path=settings_path;game.keybinds_path=settings_path;
    char *base=SDL_GetBasePath();char assets[4096],cover[4096];
    snprintf(assets,sizeof assets,"%sassets",base?base:"");SDL_free(base);
    int cover_length=snprintf(cover,sizeof cover,"%s/img/%s",assets,title->cover);
    if(cover_length<0||(size_t)cover_length>=sizeof cover)return -1;
    game.boxart_path=cover;game.window_icon_path=cover;
    recomp_launcher_set_game_version(title->version);
    recomp_launcher_set_preserve_sdl(1);
    int result=genesis_app_launcher_run(title->name,&settings,&game,assets,disc,selected_disc,disc_capacity);
    genesis_app_launcher_finish(result,&settings,&game,settings_path,NULL,selected_disc);
    fprintf(stdout,"Launcher Play result=%d title=%s version=%s\n",result,title->name,title->version);fflush(stdout);
    if(result==1)return 0;
    if(result!=0){
        char message[96];snprintf(message,sizeof message,"The shared launcher could not start (result=%d).",result);
        show_error("",message);return -1;
    }
    if(title->requires_disc){const char *extension=strrchr(selected_disc,'.');
        if(extension&&!SDL_strcasecmp(extension,".cue")){
            char prepared[4096]={0},error[512]={0};
            if(!segacd_app_import_disc(selected_disc,prepared,sizeof prepared,error,sizeof error,NULL,NULL)){
                launcher_error(error);return -1;
            }
            if(strlen(prepared)>=disc_capacity){
                launcher_error("The prepared disc path is too long.");return -1;
            }
            snprintf(selected_disc,disc_capacity,"%s",prepared);
        }
    }
    const char *picked_bios=title->requires_disc?settings.bios_path:selected_disc;
    if(strlen(picked_bios)>=bios_capacity||persist_setup(NULL,selected_disc,picked_bios)){
        show_error("","Cannot remember the selected Sega CD files.");return -1;
    }
    snprintf(selected_bios,bios_capacity,"%s",picked_bios);
    return 1;
}
