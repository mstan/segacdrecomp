/* The title's native program: generated module registry plus original-input
 * bindings (identity and mod registration only; no original bytes). */
#include "original_inputs.h"
#include "segacd_app_program.h"
extern const RecompModule *const segacd_native_main_modules[];
extern const unsigned segacd_native_main_count;
extern const RecompModule *const segacd_native_sub_modules[];
extern const unsigned segacd_native_sub_count;
int segacd_app_bind_original(const uint8_t *bios,size_t size,SegaCDImage *image)
{
    SegaCDNativeProgram program={segacd_native_main_modules,segacd_native_sub_modules,
        segacd_native_main_count,segacd_native_sub_count,segacd_program_z80_step};
    return segacd_program_bind_original(segacd_original_bindings,
        sizeof segacd_original_bindings/sizeof *segacd_original_bindings,
        bios,size,image,&program);
}
const SegaCDNativeProgram *segacd_app_program(void){return segacd_program_bound();}
