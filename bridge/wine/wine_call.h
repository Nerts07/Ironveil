/*
 * What the two halves of the Wine bridge agree on.
 *
 * The frontend is a Windows DLL and the backend a Mac library. They live in one process, but cannot call each other:
 * they use different file formats, C libraries and rules for passing arguments. Wine has a doorway for this, the unix
 * call. The Windows side gives a number and a pointer, and Wine switches to the Mac side and runs the function with
 * that number from a table in the library.
 *
 * We need one entry, because iv_call already has a number of its own.
 */
#ifndef IRONVEIL_WINE_CALL_H
#define IRONVEIL_WINE_CALL_H

#include <stdint.h>

enum { IV_WINE_ENTRY_CALL = 0 };

struct iv_wine_call {
    uint32_t function; /* enum iv_function */
    uint32_t reserved;
    uint64_t params;   /* the address of its parameters */
};

#endif
