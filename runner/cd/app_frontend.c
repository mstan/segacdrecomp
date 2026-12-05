/* The standard engine launcher owns the window and real Play action. */
#include "app_frontend.h"
#include "app_launcher.h"
#include "app_config.h"
#include "input_map.h"
#include "segacd_primary_input.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>
static const SegaCDAppTitle *active;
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
    char error[512];memset(out,0,sizeof *out);
    SegaCDImage *image=segacd_image_open_expected(path,NULL,error,sizeof error);
    if(image){out->iso_ok=active->accept_disc(segacd_image_sha256(image));segacd_image_close(image);}
    out->verdict=out->iso_ok?1:3;
    snprintf(out->detail,sizeof out->detail,"%s",out->iso_ok?"Supported original disc":"Select the original disc supported by this build");
    return out->iso_ok;
}
int segacd_app_launch(const SegaCDAppTitle *title,const char *settings_path,
    const char *bios,const char *disc,char *selected_bios,size_t bios_capacity,
    char *selected_disc,size_t disc_capacity)
{
    static const char *const discs[]={"*.sgcd","*.cue","*.bin","*.iso","*.chd","*.zip"};
    static const char *const firmware[]={"*.bin","*.rom"};
    active=title;
    app_config_defaults();input_map_init_defaults();app_config_load(settings_path);
    RecompLauncherCSettings settings;genesis_app_launcher_settings(&settings);
    settings.fullscreen=0;
    if(bios)snprintf(settings.bios_path,sizeof settings.bios_path,"%s",bios);
    RecompLauncherCGameInfo game={0};
    game.name=title->name;game.platform="SEGA GENESIS / SEGA CD";
    game.num_players=1;game.rom_noun="Disc";game.has_bios=1;
    game.bios_name="Sega CD BIOS";game.bios_verify=verify_bios;
    game.bios_patterns=firmware;game.num_bios_patterns=2;
    game.bios_filter_desc="Original Sega CD BIOS";
    game.rom_patterns=discs;game.num_rom_patterns=6;game.rom_filter_desc="Original Sega CD disc image";
    game.disc_verify=verify_disc;game.host_persists_paths=1;
    game.known_sha256=segacd_primary_sha256;game.num_known_sha256=1;
    game.config_path=settings_path;game.keybinds_path=settings_path;
    char *base=SDL_GetBasePath();char assets[4096];
    snprintf(assets,sizeof assets,"%sassets",base?base:"");SDL_free(base);
    int result=genesis_app_launcher_run(title->name,&settings,&game,assets,disc,selected_disc,disc_capacity);
    fprintf(stdout,"Launcher Play result=%d title=%s version=%s\n",result,title->name,title->version);fflush(stdout);
    if(result==1)return 0;
    if(result!=0){fprintf(stderr,"The shared launcher could not start (result=%d)\n",result);return -1;}
    snprintf(selected_bios,bios_capacity,"%s",settings.bios_path);
    return 1;
}
