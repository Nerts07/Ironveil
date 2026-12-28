// Stand-ins for the Windows headers that Microsoft's DXBC converter includes, so that it builds on macOS without changes.
// Most of it is in DXC's own adapter for other systems. This adds the little that is left.
#pragma once
#include "rpcndr.h"
#include "dxc/Support/WinFunctions.h"

#include <ctime>

#define __assume(condition) __builtin_assume(condition)
#ifndef _countof
#define _countof(array) (sizeof(array) / sizeof(*(array)))
#endif
#ifndef MAKEFOURCC
#define MAKEFOURCC(a, b, c, d) (static_cast<UINT>(a) | static_cast<UINT>(b) << 8 | static_cast<UINT>(c) << 16 | static_cast<UINT>(d) << 24)
#endif

typedef int64_t INT64;
#define CONST const
#define _UI8_MAX 0xffu

#define WINAPI_PARTITION_APP 1
#define WINAPI_PARTITION_GAMES 1
#define WINAPI_FAMILY_PARTITION(partitions) (partitions)

// Notes for Microsoft's code checker, which DXC's adapter does not know. They mean nothing to a compiler.
#define __override
#define _In_reads_bytes_(size)
#define _Outptr_result_bytebuffer_maybenull_(size)
#define _Outptr_result_maybenull_z_
#define __field_ecount_part(size, used)
#define __in_ecount(count)
#define __in_range(low, high)
#define __out_ecount(count)

#ifndef NOMINMAX  // as on Windows, but not as macros
template <class A, class B> constexpr auto min(A a, B b) { return a < b ? a : b; }
template <class A, class B> constexpr auto max(A a, B b) { return a > b ? a : b; }
#endif

// The converter only measures how long it takes, for a trace that does not exist here.
inline BOOL QueryPerformanceCounter(LARGE_INTEGER* now) {
    now->QuadPart = static_cast<LONGLONG>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
    return TRUE;
}

// Other compilers cannot read the ID that Microsoft's header gives this interface.
CROSS_PLATFORM_UUIDOF(IDxbcConverter, "5F956ED5-78D1-4B15-8247-F7187614A041")
