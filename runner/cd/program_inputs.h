#ifndef SEGACD_PROGRAM_INPUTS_H
#define SEGACD_PROGRAM_INPUTS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Identity of one original-derived program image (never its bytes). */
typedef struct {
    const char *name;
    size_t size;
    const char *sha256;
} SegaCDProgramImageBinding;
int segacd_program_image_matches(const uint8_t *,size_t,const char *sha256);
#ifdef __cplusplus
}
#endif
#endif
