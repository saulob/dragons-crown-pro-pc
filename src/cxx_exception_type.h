/* Names the type of a C++ exception that libunwind raised through Windows SEH, for the crash report. */
#ifndef DCP_CXX_EXCEPTION_TYPE_H
#define DCP_CXX_EXCEPTION_TYPE_H

#include <stddef.h>
#include <stdint.h>

#define DCP_CXX_EXCEPTION_CODE 0x20474343u

/* libc++abi on x64 SEH: ExceptionInformation[0] is the _Unwind_Exception, whose class is "CLNGC++\0" for a primary
 * exception, and the header's std::type_info* sits 0x50 bytes before it. The Itanium type_info holds its name after
 * the vtable pointer. */
#define DCP_CXX_PRIMARY_CLASS UINT64_C(0x434C4E47432B2B00)
#define DCP_CXX_TYPE_BEFORE_UNWIND 0x50u

/* Reads without faulting; 1 when all of size was read. */
typedef int (*DcpMemoryRead)(uintptr_t address, void *out, size_t size);

/* The mangled type name (std::bad_alloc is "St9bad_alloc"), or 0 when the record is not a readable libc++abi exception. */
static inline int dcp_cxx_exception_type(uintptr_t unwind, DcpMemoryRead read, char *out, size_t size) {
    uint64_t exception_class = 0;
    uintptr_t type = 0, name = 0;
    size_t length = 0;
    if (!size) return 0;
    out[0] = 0;
    if (unwind < DCP_CXX_TYPE_BEFORE_UNWIND || !read(unwind, &exception_class, sizeof(exception_class)) ||
        exception_class != DCP_CXX_PRIMARY_CLASS)
        return 0;
    if (!read(unwind - DCP_CXX_TYPE_BEFORE_UNWIND, &type, sizeof(type)) || !type ||
        !read(type + sizeof(uintptr_t), &name, sizeof(name)) || !name)
        return 0;
    for (; length + 1 < size; ++length) {
        char c = 0;
        if (!read(name + length, &c, 1) || (c && (c < 0x20 || c > 0x7e))) {
            out[0] = 0;
            return 0;
        }
        if (!c) break;
        out[length] = c;
    }
    out[length] = 0;
    return length > 0;
}

#endif
