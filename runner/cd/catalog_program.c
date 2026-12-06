/* Generated declarations are data from the title's owned-input recipe. */
#include "original_inputs.h"
#include "segacd_app_catalog.h"
#ifdef GENESIS_COMPACT_NATIVE_CATALOGS
#include "native_catalog_registry.h"
#endif
int segacd_app_bind_original(const uint8_t *bios,size_t size,SegaCDImage *image)
{
    return segacd_program_bind_original(segacd_original_bindings,
        sizeof segacd_original_bindings/sizeof *segacd_original_bindings,
        bios,size,image,segacd_catalog_z80_step);
}
const SegaCDNativeProgram *segacd_app_program(void){return segacd_program_bound();}
void segacd_app_qualify_regions(SegaCDMachine *machine)
{
#if defined(GENESIS_CATALOG_HAS_EFFECTS) && GENESIS_CATALOG_HAS_EFFECTS
    static const M68kStepEffectModule main_effects[]={GENESIS_CATALOG_MAIN_EFFECT_MODULES};
    static const M68kStepEffectModule sub_effects[]={GENESIS_CATALOG_SUB_EFFECT_MODULES};
    (void)segacd_coordinator_region_effects(&machine->coordinator,SEGACD_MAIN,main_effects,sizeof main_effects/sizeof *main_effects);
    (void)segacd_coordinator_region_effects(&machine->coordinator,SEGACD_SUB,sub_effects,sizeof sub_effects/sizeof *sub_effects);
#if defined(GENESIS_CATALOG_HAS_REGISTER_SPANS) && GENESIS_CATALOG_HAS_REGISTER_SPANS
    (void)segacd_coordinator_register_spans(&machine->coordinator,SEGACD_MAIN,genesis_spans_main_spans,genesis_spans_main_count);
    (void)segacd_coordinator_register_spans(&machine->coordinator,SEGACD_SUB,genesis_spans_sub_spans,genesis_spans_sub_count);
#if defined(GENESIS_CATALOG_HAS_FLOW_SPANS) && GENESIS_CATALOG_HAS_FLOW_SPANS && defined(M68K_STEP_HAS_FLOW_SPANS)
    (void)segacd_coordinator_flow_spans(&machine->coordinator,SEGACD_MAIN,genesis_spans_main_flow_spans,genesis_spans_main_flow_count);
    (void)segacd_coordinator_flow_spans(&machine->coordinator,SEGACD_SUB,genesis_spans_sub_flow_spans,genesis_spans_sub_flow_count);
#endif
#endif
#else
    (void)machine;
#endif
}
