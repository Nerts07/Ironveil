// The few things of Windows and Wine that the driver uses. Written out here, because the ARM part is built without the headers
// of Windows.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int BOOL;
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef void* HANDLE;
typedef unsigned short WCHAR;
typedef struct { uint16_t length, room; WCHAR* text; } UNICODE_STRING;
typedef struct { uint64_t module, functions; } UNIX_LIBRARY;

#define CURRENT_PROCESS ((HANDLE)(intptr_t)-1)
#define LOAD_UNIX_LIBRARY 1002  // Wine's own number: it loads a Mac library by its name, from the folders in WINEDLLPATH

__declspec(dllimport) HANDLE __stdcall LoadLibraryW(const WCHAR* name);
__declspec(dllimport) LONG __stdcall NtQueryVirtualMemory(HANDLE process, const void* address, int kind, void* answer, size_t size, size_t* used);

#ifdef __i386__
void bundle_gl_start(uint64_t functions);
void bundle_gl_thread_begins(void);
void bundle_gl_thread_ends(void);
#endif
