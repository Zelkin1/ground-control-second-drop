// Wall-clock timer for measuring how long the simulator takes to compute each tick. This file
// includes windows.h and not sim.h. TODO: confirm why; bridge.c compiles both together.

#include <windows.h>


// `read_clock_seconds` returns the Windows high-resolution performance counter in seconds.
// Only differences between two readings are meaningful; the zero point is arbitrary.
double read_clock_seconds(void) {
    LARGE_INTEGER frequency;
    LARGE_INTEGER count;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&count);
    return (double)count.QuadPart / (double)frequency.QuadPart;
}
