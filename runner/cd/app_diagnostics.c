#include "app_diagnostics.h"
#include "app_config.h"
#include "app_import.h"
#include "sha256.h"
#include <recomp_diagnostics/replay_c.h>
#include <SDL2/SDL.h>
#include <stdio.h>
#include <time.h>
#include <string.h>

static RecompReplayWriter *recording;
static unsigned long long rows;
static void recording_error(void)
{
    fprintf(stderr,"Input recording stopped: %s\n",recomp_replay_error(recording));
    segacd_app_record_stop();
}
void segacd_app_record_start(const SegaCDAppTitle *title,const uint8_t *bios,
    const uint8_t *disc,const uint8_t *backup,const char *settings)
{
    if(!g_app_config.replay_diagnostics)return;
    char directory[4096];const char *slash=strrchr(settings,'/'),*backslash=strrchr(settings,'\\');
    if(backslash&&(!slash||backslash>slash))slash=backslash;
    int dir_length=slash?snprintf(directory,sizeof directory,"%.*s/logs",(int)(slash-settings),settings):
        snprintf(directory,sizeof directory,"logs");
    if(dir_length<0||(size_t)dir_length>=sizeof directory||!segacd_app_make_directory(directory))return;
    char path[4096],header[512],identity[129];uint8_t digest[32];
    Sha256 hash;sha_init(&hash);sha_update(&hash,bios,SEGACD_BIOS_BYTES);sha_final(&hash,digest);
    for(unsigned n=0;n<64;++n){const uint8_t *bytes=n<32?digest:disc;
        snprintf(identity+n*2,3,"%02x",bytes?bytes[n%32]:0);}
    int length=snprintf(path,sizeof path,"%s/input-%llu-%llu.replay",directory,
        (unsigned long long)time(NULL),(unsigned long long)SDL_GetPerformanceCounter());
    if(length<0||(size_t)length>=sizeof path)return;
    snprintf(header,sizeof header,"SEGACD_INPUT_V1\nversion=%s\nbios=%.64s\ndisc=%.64s\n",
        title->version,identity,identity+64);
    recording=recomp_replay_create();rows=0;
    if(!recording){fprintf(stderr,"Cannot create the input recorder\n");return;}
    const RecompReplaySidecar configuration={settings,""};
    char copied_settings[4120];snprintf(copied_settings,sizeof copied_settings,"%s.config.ini",path);
    RecompReplaySidecar copies=configuration;copies.dest=copied_settings;
    if(!recomp_replay_begin_with_sidecars(recording,path,header,&copies,1,NULL,0)||
       !recomp_replay_snapshot_raw(recording,backup,SEGACD_BACKUP_BYTES)){
        recording_error();return;
    }
    fprintf(stdout,"Input recording: %s\n",path);
}
void segacd_app_record_frame(uint64_t frame,uint16_t p1,uint16_t p2)
{
    if(!recording)return;
    /* Keep a bounded player-report attachment, without a wall-clock cutoff. */
    if(rows>=4000000u){fprintf(stderr,"Input recording reached its row capacity\n");segacd_app_record_stop();return;}
    char row[96];snprintf(row,sizeof row,"I %llu %04x %04x\n",(unsigned long long)frame,p1,p2);
    if(!recomp_replay_line(recording,row)){recording_error();return;}
    ++rows;
}
void segacd_app_record_stop(void)
{
    if(!recording)return;
    if(!recomp_replay_end(recording))fprintf(stderr,"Input recording: %s\n",recomp_replay_error(recording));
    const char *error=recomp_replay_destroy(recording);recording=NULL;
    if(error&&*error)fprintf(stderr,"Input recording: %s\n",error);
}
