#pragma once
#include "program_inputs.h"
#include "machine.h"
#include "disc_image.h"

typedef enum {
    SEGACD_SOURCE_UNAVAILABLE,SEGACD_SOURCE_BIOS,SEGACD_SOURCE_FILE,
    SEGACD_SOURCE_SECTORS,SEGACD_SOURCE_VECTOR
} SegaCDOriginalSourceKind;
typedef struct {int32_t lba;unsigned offset,bytes;} SegaCDOriginalSegment;
typedef struct SegaCDOriginalSource {
    SegaCDOriginalSourceKind kind;
    const char *name;
    size_t offset,bytes;
    const struct SegaCDOriginalSource *first,*second;
    const SegaCDOriginalSegment *segments;
    size_t segment_count;
} SegaCDOriginalSource;
typedef struct {
    const SegaCDProgramImageBinding *image;
    const SegaCDOriginalSource *source;
    const M68kStepModule *module;
    unsigned cpu;
} SegaCDOriginalBinding;

#ifdef __cplusplus
extern "C" {
#endif
/* Only original-input-derived images are registered. A diagnostic RAM capture
 * is provenance, never a required player file or an unbound native module. */
int segacd_program_bind_original(const SegaCDOriginalBinding *,size_t,
    const uint8_t *bios,size_t,SegaCDImage *,void (*z80_step)(void));
const SegaCDNativeProgram *segacd_program_bound(void);
int segacd_app_bind_original(const uint8_t *,size_t,SegaCDImage *);
const SegaCDNativeProgram *segacd_app_program(void);
void segacd_app_qualify_regions(SegaCDMachine *);
#ifdef __cplusplus
}
#endif
