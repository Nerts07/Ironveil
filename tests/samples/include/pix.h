// Stands in for Microsoft's library that leaves marks for profiling tools. Marks never change what is drawn.
#pragma once
template <typename... Arguments> void PIXBeginEvent(Arguments&&...) {}
template <typename... Arguments> void PIXEndEvent(Arguments&&...) {}
template <typename... Arguments> void PIXSetMarker(Arguments&&...) {}
template <typename... Arguments> unsigned long long PIX_COLOR(Arguments&&...) { return 0; }
template <typename... Arguments> unsigned long long PIX_COLOR_INDEX(Arguments&&...) { return 0; }
#define PIXScopedEvent(...) ((void)0)
