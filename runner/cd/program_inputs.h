#ifndef SEGACD_PROGRAM_INPUTS_H
#define SEGACD_PROGRAM_INPUTS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *name;
    size_t size;
    const char *sha256;
    int (*bind_image)(const uint8_t *,size_t);
} SegaCDProgramImageBinding;
int segacd_program_image_matches(const uint8_t *,size_t,const char *sha256);
/* Images are derived automatically from the original player inputs. This
 * cache is private runtime/build data and is never a package resource. */
int segacd_program_bind_inputs(const SegaCDProgramImageBinding *,size_t,
    const uint8_t *bios,size_t bios_size,const char *cache_directory);
#ifdef __cplusplus
}
#endif
#endif
