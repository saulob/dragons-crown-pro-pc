#include "../../src/native_frames.c"

#include "fixture.h"

int fixture_lists_native_frames(const char *game) {
    for (size_t i = 0; i < sizeof(kBuilds) / sizeof(*kBuilds); ++i)
        if (!strcmp(game, kBuilds[i].game)) return kBuilds[i].part != SEARCHED;
    return -1;
}

void fixture_native_frames(Fx *fx, const char *layout) {
    for (size_t i = 0; i < sizeof(kBuilds) / sizeof(*kBuilds); ++i) {
        const BuildWindows *build = &kBuilds[i];
        if (strcmp(layout, build->game) || build->part == SEARCHED) continue;
        fx_context(fx, "Native frames");
        FX_SHAPE(fx, build->part, kPartWindow);
        FX_SHAPE(fx, build->kick, kKickWindow);
        FX_SHAPE(fx, build->kick + KICK_TICKS, kTicksCompare);
        fx_rel(fx, build->kick + KICK_RING_LEA + 3, build->kick + KICK_RING_LEA + 7, 0x40);
        FX_SHAPE(fx, build->render, kRenderWindow);
        FX_SHAPE(fx, build->worker, kWorkerWindow);
        FX_SHAPE(fx, build->end_frame, kEndFrameWindow);
        fx_call_to(fx, build->render + RENDER_END_FRAME_CALL, build->end_frame);
        static const unsigned char kStub[] = {0xff, 0x25, 0, 0, 0, 0};
        const uint64_t clear = fx_alloc(fx, sizeof(kStub)), wait = fx_alloc(fx, sizeof(kStub)), np = fx_alloc(fx, sizeof(kStub));
        FX_BYTES(fx, clear, kStub);
        FX_BYTES(fx, wait, kStub);
        FX_BYTES(fx, np, kStub);
        fx_call_to(fx, build->render + RENDER_CLEAR, clear);
        fx_call_to(fx, build->render + RENDER_WAIT, wait);
        fx_call_to(fx, build->end_frame + END_FRAME_NP, np);
        const uint64_t reset = fx_call(fx, build->worker + WORKER_RESET, 0x20);
        FX_SHAPE(fx, reset, kResetBody);
    }
}
