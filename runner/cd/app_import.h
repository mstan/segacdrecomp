#pragma once
#include "app_launcher.h"
#ifdef __cplusplus
extern "C" {
#endif
int segacd_app_import_disc(const char *,char *,size_t,char *,size_t,
    RecompLauncherCPrepareProgressFn,void *);
int segacd_app_profile_path(const char *,char *,size_t);
int segacd_app_make_directory(const char *);
int segacd_app_library_directory(char *,size_t);
#ifdef __cplusplus
}
#endif
