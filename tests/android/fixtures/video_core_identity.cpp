#include <cstdio>

#ifndef FIXTURE_IDENTITY
#error FIXTURE_IDENTITY is the capability identity under test
#endif

static const char kIdentity[] = FIXTURE_IDENTITY;

#ifdef FIXTURE_WRITE_ONLY_ANCHOR
static volatile const char* g_anchor = kIdentity;
extern "C" __attribute__((visibility("default"))) int fixture_init() {
    g_anchor = kIdentity;
    return 0;
}
#else
extern "C" __attribute__((visibility("default"))) int fixture_init() {
    std::printf("GPU: %s\n", kIdentity);
    return 0;
}
#endif
