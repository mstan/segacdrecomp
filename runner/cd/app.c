#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <recomp_input.h>
/* Small original-program consumer for the reusable Sega CD machine.
 * Window/audio delivery never drives emulated clocks. */
#include "machine.h"
#include "device_events.h"
#include "audio_native.h"
#include "backup.h"
#include "debug.h"
#include "disc_image.h"
#include "app_title.h"
#include "app_mods.h"
#include "preloaded_mods.h"
#include "app_launcher.h"
#include "app_config.h"
#include "input_map.h"
#include "gamepad.h"
#include "app_frontend.h"
#include "app_diagnostics.h"
#include "app_import.h"
#include "segacd_primary_input.h"
#include "program_inputs.h"
#include "execution_profile.h"
#include "bios_services.h"
#include "presentation.h"
#include "build_quality.h"

#include "audio.h"
#include "engine_worker.h"
#include "host_wait.h"
#include "video/genesis_hd_gpu.h"
#include "persist_writer.h"
#include <SDL2/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t g_ram[0x10000];
static SegaCDMachine machine;
static void *widescreen;
static const SegaCDAppTitle *title=&segacd_app_title;
typedef struct {uint64_t first,duration;uint16_t mask;} PadEvent;
static PadEvent pad_events[128];static size_t pad_count;
static int parse_number(const char *text,uint64_t *out)
{
    if(!text||!*text||*text=='-'||*text=='+')return 0;
    char*end;errno=0;unsigned long long v=strtoull(text,&end,0);
    if(errno||*end)return 0;
    *out=(uint64_t)v;return 1;
}
static int parse_sha256(const char *text,uint8_t out[32])
{
    if(!text||strlen(text)!=64)return 0;
    for(unsigned n=0;n<64;n++) {
        unsigned char c=(unsigned char)text[n];unsigned v;
        if(c>='0'&&c<='9')v=c-'0';
        else if(c>='a'&&c<='f')v=c-'a'+10u;
        else if(c>='A'&&c<='F')v=c-'A'+10u;
        else return 0;
        if(n&1)out[n/2]|=(uint8_t)v;else out[n/2]=(uint8_t)(v<<4);
    }
    return 1;
}
static int parse_pad(const char *text)
{
    char*end;uint64_t frame,duration,mask;
    if(!text||pad_count==128||*text=='-'||*text=='+')return 0;
    errno=0;frame=strtoull(text,&end,10);if(errno||end==text||*end++!=':')return 0;
    const char*next=end;if(*next=='-'||*next=='+')return 0;
    duration=strtoull(next,&end,10);if(errno||end==next||*end++!=':')return 0;
    next=end;if(*next=='-'||*next=='+')return 0;
    mask=strtoull(next,&end,0);
    if(errno||end==next||*end||!duration||mask>0xfffu||frame>UINT64_MAX-duration)return 0;
    pad_events[pad_count++]=(PadEvent){frame,duration,(uint16_t)mask};return 1;
}
/* Input recording playback (the recorder's SEGACD_INPUT_V1 rows, "I frame
 * p1 p2" in hex). Rows are indexed by machine frame, the same index the
 * recorder and --pad use. Start the run with the recording's .sav as
 * --backup and its .config.ini as --settings to reproduce the session. */
static uint16_t *replay_pad[2];static uint64_t replay_frames;
static int load_replay(const char *path)
{
    FILE *f=fopen(path,"rb");if(!f)return 0;
    char line[256];int ok=fgets(line,sizeof line,f)&&!strncmp(line,"SEGACD_INPUT_V1",15);
    uint64_t capacity=0;
    while(ok&&fgets(line,sizeof line,f)) {
        unsigned long long frame;unsigned p1,p2;
        if(line[0]!='I')continue;
        if(sscanf(line,"I %llu %x %x",&frame,&p1,&p2)!=3||frame>=4000000u||p1>0xfffu||p2>0xfffu){ok=0;break;}
        if(frame>=capacity) {
            uint64_t grown=capacity?capacity:4096u;while(grown<=frame)grown*=2u;
            for(unsigned port=0;port<2&&ok;++port) {
                uint16_t *p=realloc(replay_pad[port],(size_t)grown*sizeof *p);
                if(!p){ok=0;break;}
                memset(p+capacity,0,(size_t)(grown-capacity)*sizeof *p);replay_pad[port]=p;
            }
            capacity=grown;
        }
        if(!ok)break;
        replay_pad[0][frame]=(uint16_t)p1;replay_pad[1][frame]=(uint16_t)p2;
        if(frame+1u>replay_frames)replay_frames=frame+1u;
    }
    if(ferror(f))ok=0;
    fclose(f);
    if(ok)fprintf(stdout,"Input replay: %s (%llu frames)\n",path,(unsigned long long)replay_frames);
    return ok;
}
static uint16_t replay_input(unsigned port,uint64_t frame)
{return frame<replay_frames?replay_pad[port][frame]:0;}
static uint16_t scripted_pad(uint64_t frame)
{
    uint16_t buttons=replay_input(0,frame);
    for(size_t i=0;i<pad_count;++i)if(frame>=pad_events[i].first&&frame-pad_events[i].first<pad_events[i].duration)buttons|=pad_events[i].mask;
    return buttons;
}
static int read_bios(const char *path,uint8_t *bytes)
{
    SDL_RWops*f=SDL_RWFromFile(path,"rb");if(!f)return 0;
    int ok=SDL_RWsize(f)==SEGACD_BIOS_BYTES&&SDL_RWread(f,bytes,SEGACD_BIOS_BYTES,1)==1;
    if(SDL_RWclose(f))ok=0;
    return ok;
}
static int media_read(void*image,int32_t lba,uint8_t raw[2352])
{return segacd_image_read(image,lba,raw);}
static void media_cancel(void *image){segacd_image_prefetch_cancel(image);}
static void *media_worker_create(void){return genesis_worker_create();}
static int media_worker_start(void*w,void(*task)(void*),void*user)
{return genesis_worker_try_start((GenesisWorker*)w,task,user);}
static int media_worker_busy(void*w){return genesis_worker_busy((GenesisWorker*)w);}
static void media_worker_destroy(void*w){genesis_worker_destroy((GenesisWorker*)w);}
static int dump_file(const char *directory,const char *name,const void *data,size_t bytes)
{
    char path[4096];int n=snprintf(path,sizeof path,"%s/%s",directory,name);
    if(n<0||(size_t)n>=sizeof path)return 0;
    FILE*f=fopen(path,"wb");if(!f)return 0;
    int ok=fwrite(data,1,bytes,f)==bytes;if(fclose(f))ok=0;return ok;
}
#if SEGACD_DEVICE_EVENTS_ENABLED
static void write_device_event(void *user,const SegaCDDeviceEvent *e)
{
    FILE *f=user;
    fwrite(e,sizeof *e,1,f);
}
/* The whole retained device event ring, oldest first, as packed
 * SegaCDDeviceEvent records (host byte order, 24 bytes each). */
static int dump_device_events(const char *directory)
{
    char path[4096];int n=snprintf(path,sizeof path,"%s/device-events.bin",directory);
    if(n<0||(size_t)n>=sizeof path)return 0;
    FILE*f=fopen(path,"wb");if(!f)return 0;
    segacd_device_events_query(0,UINT32_MAX,write_device_event,f);
    int ok=!ferror(f);if(fclose(f))ok=0;return ok;
}
#endif
static int dump_state(const char *directory)
{
    uint8_t cram_bytes[sizeof machine.vdp.cram];
    uint8_t vsram_bytes[sizeof machine.vdp.vsram];
    for(size_t i=0;i<sizeof machine.vdp.cram/sizeof machine.vdp.cram[0];++i) {
        cram_bytes[i*2u]=(uint8_t)(machine.vdp.cram[i]>>8);
        cram_bytes[i*2u+1u]=(uint8_t)machine.vdp.cram[i];
    }
    for(size_t i=0;i<sizeof machine.vdp.vsram/sizeof machine.vdp.vsram[0];++i) {
        vsram_bytes[i*2u]=(uint8_t)(machine.vdp.vsram[i]>>8);
        vsram_bytes[i*2u+1u]=(uint8_t)machine.vdp.vsram[i];
    }
    int ok=dump_file(directory,"main-ram.bin",g_ram,65536);
    ok&=dump_file(directory,"sub-prg.bin",machine.devices.prg,sizeof machine.devices.prg);
    ok&=dump_file(directory,"word-ram.bin",machine.devices.word,sizeof machine.devices.word);
    ok&=dump_file(directory,"backup-ram.bin",machine.devices.backup,sizeof machine.devices.backup);
    ok&=dump_file(directory,"z80-ram.bin",machine.bus.z80_ram,sizeof machine.bus.z80_ram);
    ok&=dump_file(directory,"vram.bin",machine.vdp.vram,sizeof machine.vdp.vram);
    ok&=dump_file(directory,"vdp-registers.bin",machine.vdp.reg,sizeof machine.vdp.reg);
    /* CRAM uses the renderer's packed 9-bit BGR representation. All word
     * snapshots are explicitly big-endian, independent of the host. */
    ok&=dump_file(directory,"cram9.be16",cram_bytes,sizeof cram_bytes);
    ok&=dump_file(directory,"vsram.be16",vsram_bytes,sizeof vsram_bytes);
    ok&=dump_file(directory,"frame.argb",segacd_machine_pixels(&machine),sizeof machine.pixels);
#if SEGACD_DEVICE_EVENTS_ENABLED
    ok&=dump_device_events(directory);
#endif
    return ok;
}
#if SEGACD_ENABLE_QA
static void debug_write_log(void *user,const char *space,uint32_t offset,const uint8_t *bytes,size_t size)
{
    const SegaCDMachine*m=user;
    /* A poke may change code in any space, ROM included: re-prove native code. */
    segacd_native_invalidate();
    printf("QA write frame=%llu space=%s offset=%X bytes=",(unsigned long long)m->frames,space,offset);
    for(size_t i=0;i<size;++i)printf("%02X",bytes[i]);
    putchar('\n');fflush(stdout);
}
#endif
static int debug_capture(void *user,const char *path,const SegaCDMachine *m)
{
    (void)user;
    unsigned width=m->width,height=m->height,pitch=GVDP_MAX_WIDTH*sizeof(uint32_t);
    const uint32_t *pixels=widescreen ?
        title->view_frame(widescreen,&width,&height,&pitch) : segacd_machine_pixels(m);
    if(!pixels)return 0;
    FILE*f=fopen(path,"wb");if(!f)return 0;
    int ok=fprintf(f,"P6\n%u %u\n255\n",width,height)>0;
    for(unsigned y=0;ok&&y<height;++y)for(unsigned x=0;x<width;++x) {
        uint32_t p=*(const uint32_t *)((const uint8_t *)pixels+(size_t)y*pitch+x*sizeof(uint32_t));
        uint8_t rgb[3]={(uint8_t)(p>>16),(uint8_t)(p>>8),(uint8_t)p};
        if(fwrite(rgb,1,3,f)!=3){ok=0;break;}
    }
    if(fclose(f))ok=0;
    return ok;
}
int main(int argc,char **argv)
{
    SDL_SetMainReady();
    /* Compiled build profile and title/engine/UI/companion commits. */
    genesis_build_quality_report();
    const char *bios_path=NULL,*disc_path=NULL,*backup_path=NULL,*dump_dir=NULL,*wav_path=NULL,*settings_path=NULL;
    const char *disc_identity=NULL;uint8_t expected_disc[32];
    uint64_t frame_limit=0,view_width=0;
#if SEGACD_ENABLE_QA
    uint64_t debug_port=0;
#endif
    int headless=0,mute=0,debug_requested=0,start_paused=0,scripted_input_only=0;
    for(int i=1;i<argc;++i) {
        if(!strcmp(argv[i],"--headless"))headless=1;
        else if(!strcmp(argv[i],"--scripted-input-only"))scripted_input_only=1;
        else if(!strcmp(argv[i],"--mute"))mute=1;
#if SEGACD_ENABLE_QA
        else if(!strcmp(argv[i],"--start-paused"))start_paused=1;
        else if(i+1<argc&&!strcmp(argv[i],"--debug-port")){if(!parse_number(argv[++i],&debug_port)||debug_port>65535)return 2;debug_requested=1;}
#endif
        else if(i+1<argc&&!strcmp(argv[i],"--bios"))bios_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--disc"))disc_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--disc-image-sha256"))disc_identity=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--backup"))backup_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--settings"))settings_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--dump"))dump_dir=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--wav"))wav_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--frames")){if(!parse_number(argv[++i],&frame_limit))return 2;}
        else if(i+1<argc&&!strcmp(argv[i],"--view-width")){if(!parse_number(argv[++i],&view_width)||view_width<320||view_width>title->max_view_width)return 2;}
        else if(i+1<argc&&!strcmp(argv[i],"--pad")){if(!parse_pad(argv[++i]))return 2;}
        else if(i+1<argc&&!strcmp(argv[i],"--replay")){if(!load_replay(argv[++i])){fprintf(stderr,"Cannot read input replay %s\n",argv[i]);return 2;}}
        else {fprintf(stderr,"Unknown/incomplete option: %s\n",argv[i]);return 2;}
    }
    if((headless&&!frame_limit)||(start_paused&&!debug_requested)) {
        fprintf(stderr,"Sega CD --bios <owned BIOS> --disc <verified SGCD> [--disc-image-sha256 <expected complete image>] [--backup file] [--settings file] [--headless --frames N --mute] [--pad frame:duration:mask] [--replay input.replay] [--dump directory] [--wav file]"
#if SEGACD_ENABLE_QA
            " [--debug-port N [--start-paused]]"
#endif
            "\n");return 2;
    }
    if(disc_identity&&!parse_sha256(disc_identity,expected_disc)) {
        fprintf(stderr,"Expected disc image SHA-256 must be exactly 64 hex digits\n");return 2;
    }
    if(!headless&&view_width) {
        fprintf(stderr,"--view-width is a headless QA override; use the Graphics menu in a window.\n");
        return 2;
    }
    if(headless){SDL_setenv("SDL_AUDIODRIVER","dummy",1);mute=1;}
    if(SDL_Init(SDL_INIT_AUDIO|SDL_INIT_TIMER|SDL_INIT_VIDEO|SDL_INIT_GAMECONTROLLER)){fprintf(stderr,"SDL: %s\n",SDL_GetError());return 2;}
    char default_backup[4096],default_settings[4096];
    if(!backup_path) {
        if(!segacd_app_profile_path(title->backup_name,default_backup,sizeof default_backup)){SDL_Quit();return 2;}
        backup_path=default_backup;
    }
    if(!settings_path) {
        if(!segacd_app_profile_path(title->settings_name,default_settings,sizeof default_settings)){SDL_Quit();return 2;}
        settings_path=default_settings;
    }
    char selected_disc[4096]={0}, selected_bios[512]={0};
    int launch=segacd_app_launch(title,settings_path,bios_path,disc_path,
                          selected_bios,sizeof selected_bios,selected_disc,sizeof selected_disc);
    if(launch!=1) {
        SDL_Quit();return launch<0?2:0;
    }
    bios_path=selected_bios;disc_path=selected_disc;
    static uint8_t bios[SEGACD_BIOS_BYTES];char error[512];
    if(!read_bios(bios_path,bios)){fprintf(stderr,"BIOS must be exactly %u readable bytes\n",SEGACD_BIOS_BYTES);SDL_Quit();return 2;}
    if(!title->accept_bios(bios,sizeof bios)){fprintf(stderr,"Choose an original BIOS supported by this title.\n");SDL_Quit();return 2;}
    SegaCDImage*image=NULL;
    if(title->requires_disc){
        image=segacd_image_open_expected(disc_path,disc_identity?expected_disc:NULL,error,sizeof error);
        if(!image){fprintf(stderr,"Disc: %s\n",error);SDL_Quit();return 2;}
        if(!title->accept_disc(segacd_image_sha256(image))){fprintf(stderr,"Choose the original disc supported by this title.\n");segacd_image_close(image);SDL_Quit();return 2;}
    }
    static const SegaCDNativeProgram reference_program={0};
    uint8_t mod_bios_hash[32];
    if(rmod_sha256_bytes(bios,sizeof bios,mod_bios_hash)&&
       segacd_mod_initialize(segacd_mod_game_id(title->settings_name),mod_bios_hash,image?segacd_image_sha256(image):NULL))
        genesis_preloaded_mod_bind_image(segacd_mod_identity());
    else fprintf(stderr,"Mods could not be initialized; the original game will continue.\n");
    if((!GENESIS_LLE_BUILD&&!title->bind_inputs(bios,sizeof bios,image))||
       !segacd_machine_init(&machine,bios,sizeof bios,GENESIS_LLE_BUILD?&reference_program:title->program())){fprintf(stderr,"Program initialization failed\n");segacd_image_close(image);SDL_Quit();return 2;}
    SegaCDBackupResult loaded=segacd_backup_load(backup_path,machine.devices.backup);
    segacd_mod_bind_machine(&machine);
    if(loaded==SEGACD_BACKUP_NEW&&SEGACD_BLANK_BACKUP_SHA256[0]){
        char seed[4096];char *base=SDL_GetBasePath();
        int n=snprintf(seed,sizeof seed,"%sseed/%s",base?base:"",title->backup_name);SDL_free(base);
        if(n<0||(size_t)n>=sizeof seed||segacd_backup_load(seed,machine.devices.backup)!=SEGACD_BACKUP_OK||
           !segacd_program_image_matches(machine.devices.backup,SEGACD_BACKUP_BYTES,SEGACD_BLANK_BACKUP_SHA256)){
            fprintf(stderr,"The empty backup seed is missing or changed\n");loaded=SEGACD_BACKUP_ERROR;
        }else loaded=segacd_backup_store(backup_path,machine.devices.backup);
    }
    if(loaded==SEGACD_BACKUP_ERROR){fprintf(stderr,"Backup RAM cannot be read as exactly %u bytes; existing file retained\n",SEGACD_BACKUP_BYTES);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    uint8_t persisted[SEGACD_BACKUP_BYTES];memcpy(persisted,machine.devices.backup,sizeof persisted);
    if(image){
        if(!segacd_cdd_mount(&machine.devices.drive,segacd_image_toc(image))){segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
        segacd_coordinator_media(&machine.coordinator,media_read,image,NULL,NULL);
    }
    const char *prefetch=getenv("GENESIS_CD_MEDIA_PREFETCH");
    if(image&&(!prefetch||strcmp(prefetch,"0"))) {
        const SegaCDImageAsyncHost host={media_worker_create,media_worker_start,
                                       media_worker_busy,media_worker_destroy};
        segacd_image_set_async_host(image,&host);
        segacd_coordinator_media_cancel(&machine.coordinator,media_cancel);
    }
    if(!GENESIS_LLE_BUILD) {
        segacd_bios_services_install(&machine.coordinator,bios,sizeof bios);
        if(title->install_services)title->install_services(&machine,image);
    }
    SegaCDNativeAudio*audio=segacd_native_audio_create(1);
    if(!audio){fprintf(stderr,"Audio initialization failed\n");segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    segacd_native_audio_attach_io(audio,&machine.coordinator.io);
    machine.audio_write=segacd_native_audio_write;machine.audio_user=audio;
    audio_set_master_volume(mute?0:100);
    if(wav_path&&audio_wav_start(wav_path)!=0){fprintf(stderr,"Cannot create WAV capture\n");segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    SegaCDDebugServer*debug=NULL;
#if SEGACD_ENABLE_QA
    if(debug_requested) {
        debug=segacd_debug_start(&machine,(uint16_t)debug_port,debug_write_log,debug_capture,&machine,error,sizeof error);
        if(!debug){fprintf(stderr,"QA control: %s\n",error);audio_wav_stop();segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
        segacd_debug_pause(debug,start_paused);
        printf("QA control listening on 127.0.0.1:%u\n",segacd_debug_port(debug));fflush(stdout);
    }
#endif
    SDL_Window*window=NULL;SDL_Renderer*renderer=NULL;
    SegaCDPresentation *presentation=NULL;
    if(!headless) {
        Uint32 window_flags=SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI;
        const char *hidden=getenv("LNG_TEST_HIDDEN");
        if(hidden&&!strcmp(hidden,"1"))window_flags|=SDL_WINDOW_HIDDEN;
        window=SDL_CreateWindow(title->name,SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,672,window_flags);
        const char *render_driver=SDL_GetHint(SDL_HINT_RENDER_DRIVER);
        Uint32 renderer_flags=render_driver&&!SDL_strcasecmp(render_driver,"software")?SDL_RENDERER_SOFTWARE:SDL_RENDERER_ACCELERATED;
        if(window)renderer=genesis_hd_create_renderer(window,renderer_flags,segacd_presentation_startup_scale(settings_path));
        if(window&&!renderer)renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
        if(renderer)presentation=segacd_presentation_create(window,renderer,settings_path,mute);
        if(!presentation){fprintf(stderr,"Window/settings: %s\n",SDL_GetError());if(renderer)SDL_DestroyRenderer(renderer);if(window)SDL_DestroyWindow(window);segacd_debug_stop(debug);audio_wav_stop();segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
        gamepad_init_assigned_players(2);
    }
    if(!GENESIS_LLE_BUILD&&title->view_create&&(!headless||view_width>320)) {
        widescreen=title->view_create(&machine,title->program());
        if(!widescreen) {
            fprintf(stderr,"Cannot initialize Sega CD widescreen presentation\n");
            gamepad_shutdown();
            segacd_presentation_destroy(presentation);
            if(renderer)SDL_DestroyRenderer(renderer);if(window)SDL_DestroyWindow(window);
            segacd_debug_stop(debug);audio_wav_stop();segacd_native_audio_destroy(audio);
            segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;
        }
    }
    GenesisPersistWriter *backup_writer=genesis_persist_create(backup_path,persisted,
        sizeof persisted,segacd_atomic_file_store);
    segacd_app_record_start(title,bios,image?segacd_image_sha256(image):NULL,persisted,settings_path);
    int quit=0,paused=0,exit_code=0;
    while(!quit&&(!frame_limit||machine.frames<frame_limit)) {
        if(backup_writer&&!genesis_persist_poll(backup_writer)) {
            fprintf(stderr,"Backup write failed; previous save retained\n");exit_code=4;break;
        }
        SDL_Event event;
        while(SDL_PollEvent(&event)) {
            if(event.type==SDL_QUIT)quit=1;
            gamepad_handle_event(&event);
            if(segacd_presentation_handle_event(presentation,&event))continue;
            if(event.type==SDL_KEYDOWN&&!event.key.repeat&&event.key.keysym.scancode==SDL_SCANCODE_P){if(debug)segacd_debug_pause(debug,!segacd_debug_is_paused(debug));else paused=!paused;}
        }
        segacd_debug_poll(debug);
        if(quit||segacd_debug_quit_requested(debug))break;
        int run=!segacd_presentation_is_open(presentation)&&
            (debug?segacd_debug_should_run_frame(debug):!paused);
        segacd_presentation_set_running(presentation,run);
        audio_set_playback_enabled(run);
        if(run) {
            unsigned desired_width=headless ? (view_width ? (unsigned)view_width : 320u) :
                segacd_presentation_view_width(presentation);
            if(widescreen&&!title->view_prepare(widescreen,desired_width)) {
                fprintf(stderr,"Cannot configure Sega CD widescreen presentation\n");exit_code=2;break;
            }
            int block_input=headless||scripted_input_only||segacd_presentation_blocks_game_input(presentation);
            input_set_gameplay_blocked(block_input);
            uint16_t player1=scripted_pad(machine.frames)|segacd_debug_pad(debug,0)|input_current_mask(0);
            uint16_t player2=replay_input(1,machine.frames)|segacd_debug_pad(debug,1)|input_current_mask(1);
            segacd_app_record_frame(machine.frames,player1,player2);
            segacd_machine_pad(&machine,0,player1);
            segacd_machine_pad(&machine,1,player2);
            M68kStepResult result=segacd_machine_run_frame(&machine);
            if(result!=M68K_STEP_OK){fprintf(stderr,"Native execution stopped result=%u cpu=%u main=%06X sub=%06X Z80=%04X miss=%04X at Subclock=%llu\n",result,machine.coordinator.last_cpu,machine.coordinator.cpu[0].state.regs.PC,machine.coordinator.cpu[1].state.regs.PC,machine.z80.state.pc,machine.z80.miss_pc,(unsigned long long)machine.coordinator.device_time);exit_code=3;break;}
            SegaCDNativeAudioResult ar=segacd_native_audio_finish_frame(audio,machine.frames*896040u,(uint32_t)machine.frames,!headless);
            if(ar!=SEGACD_NATIVE_AUDIO_OK){fprintf(stderr,"Audio stopped result=%u at frame=%llu\n",ar,(unsigned long long)machine.frames);exit_code=3;break;}
            if(machine.frames%60==0) {
                if(backup_writer) {
                    if(genesis_persist_submit(backup_writer,machine.devices.backup)<0) {
                        fprintf(stderr,"Backup write failed; previous save retained\n");exit_code=4;break;
                    }
                } else if(memcmp(persisted,machine.devices.backup,sizeof persisted)) {
                    if(segacd_backup_store(backup_path,machine.devices.backup)!=SEGACD_BACKUP_OK){fprintf(stderr,"Backup write failed; previous save retained\n");exit_code=4;break;}
                    memcpy(persisted,machine.devices.backup,sizeof persisted);
                }
            }
        }
        if(!headless) {
            unsigned width=machine.width,height=machine.height,pitch=GVDP_MAX_WIDTH*sizeof(uint32_t);
            const uint32_t *pixels=widescreen ?
                title->view_frame(widescreen,&width,&height,&pitch) : segacd_machine_pixels(&machine);
            segacd_presentation_native_jobs(presentation,pixels==&machine.pixels[0][0]);
            if(!pixels||!segacd_presentation_present(presentation,pixels,
                (int)width,(int)height,(int)pitch)) {
                fprintf(stderr,"Presentation: %s\n",SDL_GetError());exit_code=2;break;
            }
        }
        if(!run){SDL_Delay(5);continue;}
    }
    if(backup_writer) {
        if(!exit_code&&!genesis_persist_flush(backup_writer,machine.devices.backup))exit_code=4;
        if(!genesis_persist_destroy(backup_writer)&&!exit_code)exit_code=4;
    } else if(!exit_code&&memcmp(persisted,machine.devices.backup,sizeof persisted)&&segacd_backup_store(backup_path,machine.devices.backup)!=SEGACD_BACKUP_OK)exit_code=4;
    if(dump_dir&&!dump_state(dump_dir))exit_code=4;
    if(dump_dir) {
        char path[4096];int n=snprintf(path,sizeof path,"%s/frame.ppm",dump_dir);
        if(n<0||(size_t)n>=sizeof path||!debug_capture(NULL,path,&machine))exit_code=4;
    }
    SegaCDNativeAudioStats stats;segacd_native_audio_get_stats(audio,&stats);
    for(unsigned cpu=0;cpu<2;++cpu) {
        /* Instructions retired natively versus on the counted floor; every
         * floor instruction is a top-level dispatch the modules did not own. */
        const SegaCDNativeCpu *n=&machine.coordinator.native[cpu];
        long double total=(long double)n->stats.native_instructions+(long double)n->stats.floor_instructions;
        double share=total>0?(double)(100.0L*n->stats.native_instructions/total):0;
        printf("CPU %s native=%llu interpreted=%llu missed=%llu nativeDispatchShare=%.2f%% lastPC=%06X\n",
            cpu?"sub68000":"main68000",
            (unsigned long long)n->stats.native_instructions,
            (unsigned long long)n->stats.floor_instructions,
            (unsigned long long)n->stats.floor_instructions,
            share,
            machine.coordinator.cpu[cpu].state.regs.PC);
#if SEGACD_NATIVE_LEDGER_ENABLED
        for(size_t i=0;i<n->ledger_used;++i)
            printf("CPU %s missed_site=%06X count=%u bytes=%016llx\n",cpu?"sub68000":"main68000",
                n->ledger[i].pc,n->ledger[i].count,(unsigned long long)n->ledger[i].fingerprint);
        if(n->ledger_dropped)
            printf("CPU %s additional_misses_unlisted=%llu retained_site_limit=%u\n",cpu?"sub68000":"main68000",
                (unsigned long long)n->ledger_dropped,(unsigned)SEGACD_NATIVE_LEDGER);
#endif
    }
    long double z80_total=(long double)machine.z80.native_steps+machine.z80.interpreted_steps;
    double z80_share=z80_total>0?(double)(100.0L*machine.z80.native_steps/z80_total):0;
    printf("CPU z80 native=%llu interpreted=%llu missed=%llu nativeDispatchShare=%.2f%% lastPC=%04X missPC=%04X\n",
        (unsigned long long)machine.z80.native_steps,(unsigned long long)machine.z80.interpreted_steps,
        (unsigned long long)machine.z80.misses.total,
        z80_share,
        machine.z80.state.pc,machine.z80.miss_pc);
    segacd_miss_report(stdout,"z80",&machine.z80.misses);
    SegaCDAppServiceStats service_stats={0};
    if(title->service_stats&&title->service_stats(&service_stats))
        printf("Host service %s installed=%d requested=%llu completed=%llu declined=%llu\n",
            service_stats.name?service_stats.name:"title",
            service_stats.installed,
            (unsigned long long)service_stats.requested,
            (unsigned long long)service_stats.completed,
            (unsigned long long)service_stats.declined);
    uint64_t bios_completed=0,bios_declined=0;
    segacd_bios_services_stats(&bios_completed,&bios_declined);
    printf("BIOS table services completed=%llu declined=%llu\n",
        (unsigned long long)bios_completed,(unsigned long long)bios_declined);
    SegaCDImageHostStats image_stats;
    if(segacd_image_host_stats(image,&image_stats))
        printf("Media rawReads=%llu residentReads=%llu hostSeeks=%llu mappedBytes=%zu privateResidentBytes=%zu\n",
            (unsigned long long)image_stats.raw_reads,(unsigned long long)image_stats.resident_reads,
            (unsigned long long)image_stats.host_seeks,image_stats.mapped_view_bytes,image_stats.private_resident_bytes);
    if(segacd_image_host_stats(image,&image_stats))
        printf("Media prefetchJobs=%llu prefetchHits=%llu prefetchFailures=%llu prefetchCancels=%llu prefetchBytes=%zu syncReadNs=%llu maxSyncReadNs=%llu\n",
            (unsigned long long)image_stats.prefetch_jobs,(unsigned long long)image_stats.prefetch_hits,
            (unsigned long long)image_stats.prefetch_failures,(unsigned long long)image_stats.prefetch_cancels,
            image_stats.prefetch_bytes,(unsigned long long)image_stats.sync_read_ns,
            (unsigned long long)image_stats.max_sync_read_ns);
    if(segacd_image_host_stats(image,&image_stats))
        printf("Media wholeIdentityChecked=%d privateSnapshotBytes=%zu\n",
            image_stats.whole_identity_checked,image_stats.private_snapshot_bytes);
    SegaCDMachineVideoStats video_stats;
    if(segacd_machine_video_stats(&machine,&video_stats))
        printf("Raster captured=%llu composed=%llu eager=%llu retainedBytes=%zu deferred=%d\n",
            (unsigned long long)video_stats.captured_rows,(unsigned long long)video_stats.composed_rows,
            (unsigned long long)video_stats.eager_rows,video_stats.retained_bytes,video_stats.deferred);
    for(unsigned n=0;n<2;++n) {
        const SegaCDNativeStats *s=&machine.coordinator.native[n].stats;
        uint64_t total=s->native_instructions+s->floor_instructions;
        printf("Native %s instructions native=%llu floor=%llu share=%.4f entries=%llu dispatches=%llu abandons=%llu returns_elsewhere=%llu proofs=%llu/%llu exceptions=%llu interrupts=%llu slices=%llu overlays=%llu\n",
            n?"Sub":"Main",(unsigned long long)s->native_instructions,(unsigned long long)s->floor_instructions,
            total?(double)s->native_instructions/(double)total:0.0,(unsigned long long)s->native_entries,
            (unsigned long long)s->dispatches,(unsigned long long)s->abandons,
            (unsigned long long)s->returns_elsewhere,
            (unsigned long long)(s->proofs-s->proof_failures),(unsigned long long)s->proofs,
            (unsigned long long)s->exceptions,(unsigned long long)s->interrupts,(unsigned long long)s->slices,
            (unsigned long long)machine.coordinator.overlay_steps[n]);
    }
    printf("Native code epochs=%llu\n",(unsigned long long)g_segacd_code_epoch);
    printf("Sega CD frames=%llu Subclock=%llu nativeMain=%llu nativeSub=%llu nativeZ80=%llu floor=%llu/%llu audioFaults=%u audioOutput=%llu\n",
        (unsigned long long)machine.frames,(unsigned long long)machine.coordinator.device_time,
        (unsigned long long)machine.coordinator.native[0].stats.native_instructions,
        (unsigned long long)machine.coordinator.native[1].stats.native_instructions,
        (unsigned long long)machine.z80.retired,
        (unsigned long long)machine.coordinator.native[0].stats.floor_instructions,
        (unsigned long long)machine.coordinator.native[1].stats.floor_instructions,stats.faults,(unsigned long long)stats.output_frames);
    printf("Audio events=%llu applied=%llu deferred=%llu underflows=%llu overflows=%llu backwards=%llu FM=%llu PSG=%llu\n",
        (unsigned long long)stats.queued_events,(unsigned long long)stats.applied_events,
        (unsigned long long)stats.deferred_events,(unsigned long long)stats.mix_underflows,
        (unsigned long long)stats.event_overflows,(unsigned long long)stats.backwards_writes,
        (unsigned long long)stats.rendered_fm_frames,(unsigned long long)stats.rendered_psg_frames);
    if(window&&exit_code&&!getenv("LNG_TEST_HIDDEN"))SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,title->name,"The game stopped. See the execution log for details.",window);
    segacd_app_record_stop();
    gamepad_shutdown();
    if(widescreen) {
        uint64_t expanded=0,original=0,rejected=0;
        title->view_stats(widescreen,&expanded,&original,&rejected);
        printf("Sega CD widescreen expanded=%llu original=%llu rejectedScenes=%llu\n",
            (unsigned long long)expanded,(unsigned long long)original,(unsigned long long)rejected);
        if(!title->view_destroy(widescreen)) {
            fprintf(stderr,"Cannot detach Sega CD presentation at shutdown\n");exit_code=2;
        } else widescreen=NULL;
    }
    segacd_presentation_destroy(presentation);
    genesis_host_wait_shutdown();
    if(renderer)SDL_DestroyRenderer(renderer);
    if(window)SDL_DestroyWindow(window);
    /* Delivery has one emulated frame of lookahead latency. Stopping does
     * not run another guest frame to manufacture future interpolation input.
     * The capture contains the explicitly counted flushed output intervals. */
    printf("Audio intervals delivered=%llu; final lookahead interval ends at stop.\n",(unsigned long long)stats.flushed_frames);
    segacd_debug_stop(debug);audio_wav_stop();segacd_native_audio_destroy(audio);segacd_mod_shutdown();segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();free(replay_pad[0]);free(replay_pad[1]);return exit_code;
}
