#pragma once
#include "app_title.h"
int segacd_app_launch(const SegaCDAppTitle *,const char *settings_path,
    const char *bios,const char *disc,char *selected_bios,size_t bios_capacity,
    char *selected_disc,size_t disc_capacity);
