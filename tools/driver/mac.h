// Shared by the Mac parts of the driver.
#pragma once
#include <cstdint>

__attribute__((format(printf, 1, 2))) void Say(const char* text, ...);  // with IRONVEIL_LOG=info

int32_t BundleGLStart(void*);
int32_t BundleGLNewList(void*);
int32_t BundleGLCarryOut(void*);
void NamesStart();
