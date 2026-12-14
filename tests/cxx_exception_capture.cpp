// Windows: the type name the crash report would read from a real throw, taken first-chance while the object is alive.
#include <cstddef>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "../src/cxx_exception_type.h"

namespace {

char* g_out = nullptr;
size_t g_size = 0;
bool g_named = false;

int ReadOwnMemory(uintptr_t address, void* out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &got) && got == size;
}

LONG CALLBACK NameThrow(EXCEPTION_POINTERS* info) {
    const EXCEPTION_RECORD* record = info->ExceptionRecord;
    if (!g_named && record->ExceptionCode == DCP_CXX_EXCEPTION_CODE && record->NumberParameters >= 1)
        g_named = dcp_cxx_exception_type(record->ExceptionInformation[0], ReadOwnMemory, g_out, g_size) != 0;
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

bool CaptureThrownTypeName(void (*thrower)(), char* out, size_t size) {
    g_out = out;
    g_size = size;
    g_named = false;
    void* handler = AddVectoredExceptionHandler(1, NameThrow);
    try {
        thrower();
    } catch (...) {
    }
    RemoveVectoredExceptionHandler(handler);
    return g_named;
}
#else
bool CaptureThrownTypeName(void (*)(), char*, size_t) { return false; }
#endif
