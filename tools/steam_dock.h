#pragma once
#ifdef __cplusplus
extern "C"
#endif
/// Call this before Wine begins. `program` is the Windows path of the program.
void steam_dock_start(const char* program);
