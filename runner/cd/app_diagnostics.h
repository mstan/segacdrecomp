#pragma once
#include "app_title.h"
/* Host recording only; errors leave gameplay running. The shared Mods choice
 * owns whether recording starts, independently of presentation settings. */
void segacd_app_record_start(const SegaCDAppTitle *,const uint8_t *bios,
    const uint8_t *disc_sha256,const uint8_t *backup,const char *settings);
void segacd_app_record_frame(uint64_t frame,uint16_t player1,uint16_t player2);
void segacd_app_record_stop(void);
