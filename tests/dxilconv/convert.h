// A plain C interface to Microsoft's DXBC converter.
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
// Turns a container with DXBC (shader model 4.0 to 5.1) into one with DXIL (6.0). Returns 0, or another number and why in
// `message`. Give the result to dxilconv_free.
__attribute__((visibility("default"))) int dxilconv_convert(
    const void* dxbc, size_t size, void** dxil, size_t* dxil_size, char* message, size_t message_size);
__attribute__((visibility("default"))) void dxilconv_free(void* dxil);
#ifdef __cplusplus
}
#endif
