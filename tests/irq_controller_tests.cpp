// The IRQ controller is shared by the guest threads (flip and event-queue registration) and the GPU threads (signals).
// Capture logs 523, 594 and 698 each died at the first guest draw with the presenter's free queue holding garbage; the
// controller's context map was inserted into by those threads without a lock. These tests run the same first-use
// sequences concurrently and are meant for a ThreadSanitizer build as well as the plain one.
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "core/platform.h"

std::atomic<int> g_assert_failures{0};

namespace {

int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                             \
    do {                                                             \
        ++g_checks;                                                  \
        if (!(condition)) {                                          \
            ++g_failures;                                            \
            std::printf("FAIL line %d: %s\n", __LINE__, #condition); \
        }                                                            \
    } while (0)

using Platform::InterruptId;

constexpr InterruptId kAll[] = {InterruptId::Compute0RelMem, InterruptId::Compute1RelMem, InterruptId::Compute2RelMem,
                                InterruptId::Compute3RelMem, InterruptId::Compute4RelMem, InterruptId::Compute5RelMem,
                                InterruptId::Compute6RelMem, InterruptId::GfxFlip,        InterruptId::GpuIdle,
                                InterruptId::GfxEop};

// Every thread touches an interrupt for the first time at the same moment, as the compute, graphics and guest threads do
// when the first frame is drawn.
void FirstUseRace() {
    for (int round = 0; round < 200; ++round) {
        Platform::IrqController controller;
        std::atomic<int> persistent_calls{0}, one_time_calls{0};
        std::atomic<bool> go{false};
        std::vector<std::thread> threads;
        int ids[16];
        for (int t = 0; t < 12; ++t) {
            threads.emplace_back([&, t] {
                while (!go.load(std::memory_order_acquire)) {
                }
                const InterruptId irq = kAll[t % std::size(kAll)];
                controller.Register(irq, [&](InterruptId) { persistent_calls.fetch_add(1); }, &ids[t]);
                controller.RegisterOnce(irq, [&](InterruptId) { one_time_calls.fetch_add(1); });
                controller.Signal(irq);
                if (t % 3 == 0) {
                    controller.Unregister(irq, &ids[t]);
                }
            });
        }
        go.store(true, std::memory_order_release);
        for (auto& thread : threads) {
            thread.join();
        }
        CHECK(persistent_calls.load() >= 12);
        CHECK(one_time_calls.load() == 12);
    }
}

// A one-time handler runs once per signal that finds it queued, in order, and a persistent handler on every signal.
void HandlerSemantics() {
    Platform::IrqController controller;
    int order = 0, first = 0, second = 0, persistent = 0;
    int uid;
    controller.Register(InterruptId::GfxFlip, [&](InterruptId) { ++persistent; }, &uid);
    controller.RegisterOnce(InterruptId::GfxFlip, [&](InterruptId) { first = ++order; });
    controller.RegisterOnce(InterruptId::GfxFlip, [&](InterruptId) { second = ++order; });
    controller.Signal(InterruptId::GfxFlip);
    CHECK(first == 1 && second == 0 && persistent == 1);
    controller.Signal(InterruptId::GfxFlip);
    CHECK(second == 2 && persistent == 2);
    controller.Signal(InterruptId::GfxFlip);
    CHECK(persistent == 3 && order == 2);
    controller.Signal(InterruptId::GfxEop);
    CHECK(persistent == 3);
    controller.Unregister(InterruptId::GfxFlip, &uid);
    controller.Signal(InterruptId::GfxFlip);
    CHECK(persistent == 3);
}

// An id beyond the table is reported by the assertion and never reaches outside the table.
void InvalidInterrupt() {
    Platform::IrqController controller;
    const int before = g_assert_failures.load();
    int calls = 0;
    controller.RegisterOnce(static_cast<InterruptId>(0x100), [&](InterruptId) { ++calls; });
    controller.Signal(static_cast<InterruptId>(0x100));
    CHECK(g_assert_failures.load() == before + 2);
    CHECK(calls == 1);
}

// Threads racing the first call get the same object.
void InstanceIsShared() {
    std::vector<Platform::IrqController*> seen(16, nullptr);
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 16; ++t) {
        threads.emplace_back([&, t] {
            while (!go.load(std::memory_order_acquire)) {
            }
            seen[t] = Platform::IrqC::Instance();
        });
    }
    go.store(true, std::memory_order_release);
    for (auto& thread : threads) {
        thread.join();
    }
    bool same = seen[0] != nullptr;
    for (auto* pointer : seen) {
        same = same && pointer == seen[0];
    }
    CHECK(same);
}

} // namespace

int main() {
    HandlerSemantics();
    InvalidInterrupt();
    InstanceIsShared();
    FirstUseRace();
    std::printf("IRQ controller tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
