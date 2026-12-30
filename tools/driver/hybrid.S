// Describes the ARM file of our driver, which holds two programs: one for ARM and one for 64-bit x86. Windows calls this ARM64X.
// Wine reads it to give each process the half that fits. Assembled once for each half. The linker (LLD) fills in most of it.
#ifdef __x86_64__
    .section .rdata,"dr"
    .balign 8
    .globl __chpe_metadata
__chpe_metadata:
    .long 1                                      // version
    .rva __hybrid_code_map                       // which parts are x86, and which ARM
    .long __hybrid_code_map_count
    .rva __x64_code_ranges_to_entry_points
    .rva __arm64x_redirection_metadata
    .rva slot, slot, slot, slot, slot            // for ways between x86 and ARM code, which the driver does not use
    .rva __arm64x_native_entrypoint
    .rva __hybrid_auxiliary_iat
    .long __x64_code_ranges_to_entry_points_count
    .long __arm64x_redirection_metadata_count
    .rva slot, slot
    .rva __arm64x_extra_rfe_table
    .long __arm64x_extra_rfe_table_size
    .rva slot
    .rva __hybrid_auxiliary_iat_copy
    .rva slot, slot, slot, slot, slot, slot, slot, slot, slot
    .section .data,"dw"
    .balign 8
slot:
    .quad 0
    .text
    .globl __icall_helper_arm64ec
__icall_helper_arm64ec:                          // the linker wants it for ARM code that calls x86 code. Nothing does
    int3
#endif

// The "load configuration" of Windows, with nothing but the way to the description.
    .section .rdata,"dr"
    .globl _load_config_used
    .balign 8
_load_config_used:
    .long 0x140
    .fill 0xc4, 1, 0
#ifdef __x86_64__
    .quad __chpe_metadata
#else
    .quad 0
#endif
    .fill 0x70, 1, 0
