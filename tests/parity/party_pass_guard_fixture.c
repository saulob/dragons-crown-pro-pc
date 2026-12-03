#include "../../src/party_pass_guard.c"

#include <string.h>

#include "fixture.h"

static int uses_seat_test(const char *layout) {
    return !strncmp(layout, "CUSA10454", 9) || !strncmp(layout, "CUSA10487", 9);
}

static const unsigned char kLoopStep[] = {0x49, 0xff, 0xc7, 0x49, 0x83, 0xff, 0x04, 0x0f, 0x85, 0, 0, 0, 0};

typedef struct {
    short bytes[96];
    size_t length;
} Code;

static void emit(Code *code, const unsigned char *bytes, size_t length) {
    for (size_t i = 0; i < length; ++i) code->bytes[code->length++] = bytes[i];
}

static void emit_branch_field(Code *code) {
    for (int i = 0; i < 4; ++i) code->bytes[code->length++] = -1;
}

static uint64_t plant_site(Fx *fx, const char *layout, int second, uint64_t lookup, uint64_t human, uint64_t step) {
    Code code = {{0}, 0};
    memset(code.bytes, 0xff, sizeof(code.bytes));
    const int seat_test = uses_seat_test(layout);
    emit(&code, (const unsigned char[]){0xe8}, 1);
    emit_branch_field(&code);
    emit(&code, (const unsigned char[]){0x48, 0x98}, 2);
    static const unsigned char imul[] = {0x48, 0x69, 0xc8, 0xb0, 0x23, 0x00, 0x00, 0x83, 0xf8, 0x03};
    static const unsigned char lea_first[] = {0x48, 0x8d, 0x84, 0x0b, 0xa8, 0x00, 0x00, 0x00};
    static const unsigned char lea_second[] = {0x49, 0x8d, 0x84, 0x0e, 0xa8, 0x00, 0x00, 0x00};
    if (seat_test && !second) emit(&code, (const unsigned char[]){0x41, 0xbd, 0, 0, 0, 0}, 6);
    if (!seat_test && !second) emit(&code, (const unsigned char[]){0xbf, 0, 0, 0, 0}, 5);
    emit(&code, imul, sizeof(imul));
    emit(&code, second ? lea_second : lea_first, 8);
    size_t human_call = 0;
    if (seat_test) {
        static const unsigned char first_tail[] = {0x4c, 0x0f, 0x46, 0xe8, 0x4c, 0x89, 0xef};
        static const unsigned char second_tail[] = {0xbb, 0, 0, 0, 0, 0x48, 0x0f, 0x46, 0xd8, 0x48, 0x89, 0xdf};
        emit(&code, second ? second_tail : first_tail, second ? sizeof(second_tail) : sizeof(first_tail));
        human_call = code.length;
        emit(&code, (const unsigned char[]){0xe8}, 1);
        emit_branch_field(&code);
        emit(&code, (const unsigned char[]){0x84, 0xc0, 0x0f, 0x84}, 4);
    } else {
        static const unsigned char tail[] = {0x48, 0x0f, 0x46, 0xf8, 0x48, 0x8d, 0x05, 0x10, 0, 0, 0, 0x8b, 0x00,
                                             0x85, 0x87, 0xe4, 0x21, 0, 0, 0x0f, 0x85};
        emit(&code, tail, sizeof(tail));
    }
    emit_branch_field(&code);
    const uint64_t at = fx_alloc(fx, code.length);
    fx_shape(fx, at, code.bytes, code.length);
    fx_call_to(fx, at, lookup);
    if (seat_test) fx_call_to(fx, at + human_call, human);
    fx_rel_to(fx, at + code.length - 4, at + code.length, step);
    return at;
}

void fixture_party_pass_guard(Fx *fx, const char *layout) {
    fx_context(fx, "Party pass guard");
    const uint64_t lookup = fx_alloc(fx, sizeof(kSeatLookup) / sizeof(*kSeatLookup));
    FX_SHAPE(fx, lookup, kSeatLookup);
    const uint64_t human = fx_alloc(fx, sizeof(kLocalHuman) / sizeof(*kLocalHuman));
    FX_SHAPE(fx, human, kLocalHuman);
    const uint64_t step = fx_alloc(fx, sizeof(kLoopStep));
    FX_BYTES(fx, step, kLoopStep);
    plant_site(fx, layout, 0, lookup, human, step);
    plant_site(fx, layout, 1, lookup, human, step);
}
