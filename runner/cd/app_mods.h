#ifndef SEGACD_APP_MODS_H
#define SEGACD_APP_MODS_H
#include <recomp_mod.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "machine.h"
typedef int (*SegaCDModImageLoader)(void *,uint8_t *,size_t);
typedef int (*SegaCDModHook)(void *,const char *);
typedef void (*SegaCDModFinish)(void *,int);
/* One selected, engine-resolved batch, as in the Genesis transaction API.
 * No new package/patch parser; the existing core owns guards and rollback.
 * Identity is SHA256(original BIOS SHA256 || original disc SHA256). */
int segacd_mod_initialize(const char *,const uint8_t bios[32],const uint8_t disc[32]);
const char *segacd_mod_game_id(const char *settings_name);
const char *segacd_mod_identity(void);
void segacd_mod_bind_machine(SegaCDMachine *);
void segacd_mod_owner(const char *package,const char *feature);
void segacd_mod_program(const char *,unsigned cpu,uint32_t base,size_t,
                        SegaCDModImageLoader,void *);
int segacd_mod_apply(const char *resolved_plan,const rmod_patch *,size_t,
                     const rmod_hook *,size_t,SegaCDModHook,SegaCDModFinish,void *,uint8_t fingerprint[32]);
/* Trusted hooks obey rmod_engine's non-throwing/rollback contract. */
/* Actual load boundary, also usable by a host with an explicit load event.
 * False refuses the overlay, never the guest program. */
int segacd_mod_program_loaded(const char *,uint8_t *,size_t);
const char *segacd_mod_error(void);
void segacd_mod_shutdown(void);
#ifdef __cplusplus
}
#endif
#endif
