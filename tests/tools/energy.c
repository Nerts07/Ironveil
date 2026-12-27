// Prints average power over some seconds: the CPU power of the given processes, then the GPU power of the whole Mac.
// Usage: energy <seconds> [process id]...
// macOS 27 reports no energy for the CPU as a whole without admin rights, but it does for each of our own processes.
// IOReport is a private Apple library, so this is for measuring only. The app must never use it.
#include <CoreFoundation/CoreFoundation.h>
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

typedef struct IOReportSubscription *IOReportSubscriptionRef;
extern CFMutableDictionaryRef IOReportCopyChannelsInGroup(CFStringRef, CFStringRef, uint64_t, uint64_t, uint64_t);
extern IOReportSubscriptionRef IOReportCreateSubscription(void *, CFMutableDictionaryRef, CFMutableDictionaryRef *,
                                                          uint64_t, CFTypeRef);
extern CFDictionaryRef IOReportCreateSamples(IOReportSubscriptionRef, CFMutableDictionaryRef, CFTypeRef);
extern CFDictionaryRef IOReportCreateSamplesDelta(CFDictionaryRef, CFDictionaryRef, CFTypeRef);
extern CFStringRef IOReportChannelGetChannelName(CFDictionaryRef);
extern CFStringRef IOReportChannelGetUnitLabel(CFDictionaryRef);
extern int64_t IOReportSimpleGetIntegerValue(CFDictionaryRef, int32_t);

static double joules(CFDictionaryRef delta, const char *wanted) {
    CFArrayRef channels = CFDictionaryGetValue(delta, CFSTR("IOReportChannels"));
    for (CFIndex i = 0; channels && i < CFArrayGetCount(channels); ++i) {
        CFDictionaryRef channel = CFArrayGetValueAtIndex(channels, i);
        char name[128] = "", unit[32] = "";
        CFStringRef n = IOReportChannelGetChannelName(channel), u = IOReportChannelGetUnitLabel(channel);
        if (n) CFStringGetCString(n, name, sizeof name, kCFStringEncodingUTF8);
        if (u) CFStringGetCString(u, unit, sizeof unit, kCFStringEncodingUTF8);
        if (strcmp(name, wanted)) continue;
        double scale = unit[0] == 'm' ? 1e-3 : unit[0] == 'u' ? 1e-6 : unit[0] == 'n' ? 1e-9 : 0;
        return scale ? IOReportSimpleGetIntegerValue(channel, 0) * scale : -1;
    }
    return -1;
}

static double process_joules(int count, char **pids) {
    double total = 0;
    for (int i = 0; i < count; ++i) {
        struct rusage_info_v6 usage;
        if (proc_pid_rusage(atoi(pids[i]), RUSAGE_INFO_V6, (rusage_info_t *)&usage) == 0)
            total += (double)usage.ri_energy_nj / 1e9;
    }
    return total;
}

int main(int argc, char **argv) {
    double seconds = argc > 1 ? atof(argv[1]) : 5;
    CFMutableDictionaryRef channels = IOReportCopyChannelsInGroup(CFSTR("Energy Model"), NULL, 0, 0, 0);
    CFMutableDictionaryRef subscribed = NULL;
    IOReportSubscriptionRef subscription =
        channels ? IOReportCreateSubscription(NULL, channels, &subscribed, 0, NULL) : NULL;
    if (!subscription) return fprintf(stderr, "the energy counters are not available\n"), 1;
    struct timespec start, end;
    CFDictionaryRef before = IOReportCreateSamples(subscription, subscribed, NULL);
    double cpu_before = argc > 2 ? process_joules(argc - 2, argv + 2) : 0;
    clock_gettime(CLOCK_MONOTONIC, &start);
    usleep((useconds_t)(seconds * 1e6));
    double cpu = (argc > 2 ? process_joules(argc - 2, argv + 2) : 0) - cpu_before;
    CFDictionaryRef after = IOReportCreateSamples(subscription, subscribed, NULL);
    clock_gettime(CLOCK_MONOTONIC, &end);
    CFDictionaryRef delta = IOReportCreateSamplesDelta(before, after, NULL);
    double elapsed = (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    double gpu = joules(delta, "GPU Energy");
    if (gpu < 0) return fprintf(stderr, "no GPU energy counter\n"), 1;
    printf("%.2f %.2f\n", cpu / elapsed, gpu / elapsed);
    return 0;
}
