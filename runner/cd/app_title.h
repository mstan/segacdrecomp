#pragma once
#include "machine.h"
#include "disc_image.h"

/* A title supplies identities, content hooks and its optional renderer only. */
typedef struct SegaCDAppServiceStats {
    const char *name;
    uint64_t requested,completed,declined;
    int installed;
} SegaCDAppServiceStats;
typedef struct SegaCDAppTitle {
    const char *name, *version, *backup_name, *settings_name, *cover;
    unsigned max_view_width;
    int requires_disc;
    const SegaCDNativeProgram *(*program)(void);
    int (*bind_inputs)(const uint8_t *,size_t,SegaCDImage *);
    int (*accept_bios)(const uint8_t *,size_t);
    int (*accept_disc)(const uint8_t *);
    void (*install_services)(SegaCDMachine *,const SegaCDImage *);
    void (*qualify_regions)(SegaCDMachine *);
    void *(*view_create)(SegaCDMachine *,const SegaCDNativeProgram *);
    int (*view_prepare)(void *,unsigned);
    const uint32_t *(*view_frame)(void *,unsigned *,unsigned *,unsigned *);
    void (*view_stats)(void *,uint64_t *,uint64_t *,uint64_t *);
    int (*view_destroy)(void *);
    int (*service_stats)(SegaCDAppServiceStats *);
} SegaCDAppTitle;
extern const SegaCDAppTitle segacd_app_title;
/* Settings presentation uses the same data as the launcher/runtime. */
