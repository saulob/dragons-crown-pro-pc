// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/renderer_null/null_backend.h"

#include <algorithm>
#include <cstring>
#include "core/libraries/videoout/buffer.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"

namespace VideoCore {
namespace {

constexpr u32 GdsBytes = 64 * 1024;

NullStats g_stats;

class NullRasterizer final : public RasterizerBackend {
public:
    explicit NullRasterizer(AmdGpu::Liverpool* liverpool) : gds(GdsBytes) {
        liverpool->BindRasterizer(this);
        Core::Memory::Instance()->SetRasterizer(this);
    }

    void Draw(bool, u32, const Vulkan::PreparedDraw*) override {
        g_stats.draws.fetch_add(1, std::memory_order_relaxed);
    }
    void DrawIndirect(bool, VAddr, u32, u32, u32, VAddr, u16, u16) override {
        g_stats.draws.fetch_add(1, std::memory_order_relaxed);
    }
    void DispatchDirect() override {
        g_stats.dispatches.fetch_add(1, std::memory_order_relaxed);
    }
    void DispatchIndirect(VAddr, u32, u32) override {
        g_stats.dispatches.fetch_add(1, std::memory_order_relaxed);
    }

    bool HostMarkersEnabled() const override {
        return false;
    }
    void ScopeMarkerBegin(const std::string_view&, bool) override {}
    void ScopeMarkerEnd(bool) override {}
    void ScopedMarkerInsertColor(const std::string_view&, const u32, bool) override {}

    void FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds) override {
        if (is_gds) {
            if (u64(address) + num_bytes <= gds.size()) {
                auto* out = reinterpret_cast<u32*>(gds.data() + address);
                std::fill(out, out + num_bytes / 4, value);
            }
            return;
        }
        auto* out = reinterpret_cast<u32*>(address);
        std::fill(out, out + num_bytes / 4, value);
    }
    void CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds) override {
        if ((dst_gds && u64(dst) + num_bytes > gds.size()) ||
            (src_gds && u64(src) + num_bytes > gds.size())) {
            return;
        }
        const auto* source = src_gds ? gds.data() + src : reinterpret_cast<const u8*>(src);
        auto* target = dst_gds ? gds.data() + dst : reinterpret_cast<u8*>(dst);
        std::memmove(target, source, num_bytes);
    }
    u32 ReadDataFromGds(u32 gds_offset) override {
        u32 value = 0;
        if (u64(gds_offset) + sizeof(value) <= gds.size()) {
            std::memcpy(&value, gds.data() + gds_offset, sizeof(value));
        }
        return value;
    }
    bool InvalidateMemory(VAddr, u64, bool) override {
        return true;
    }
    void WaitHostCopies() override {}

    void DrainDrawPipe(u32, u32, const char*) override {}
    bool RunInOrder(OrderedTask task, const void* data, u32, u64) override {
        task(*this, static_cast<const u8*>(data));
        return false;
    }
    [[nodiscard]] u64 DrawPipeHead() const override {
        return 0;
    }
    [[nodiscard]] bool DrawPipeReached(u64) const override {
        return true;
    }
    [[nodiscard]] bool DrawPipeIdle() const override {
        return true;
    }
    void RetireSubmission() override {}
    void NotePendingGpuWrite(VAddr, u64) override {}
    void WaitDeferredSignals() override {}
    void SignalAfterHostCopies(std::function<void()> signal) override {
        signal();
    }
    void ProcessDownloadImages() override {}

    void MapMemory(VAddr, u64) override {}
    void RegisterMemory(VAddr, u64) override {}
    void UnmapMemory(VAddr, u64) override {}

    u64 Flush() override {
        return 0;
    }
    void Finish() override {}
    void OnSubmit() override {}

    Vulkan::DrawPreparation* DrawPreparationOrNull() override {
        return nullptr;
    }

private:
    std::vector<u8> gds;
};

struct NullFrame : PresentFrame {};

class NullPresenter final : public PresenterBackend {
public:
    explicit NullPresenter(AmdGpu::Liverpool* liverpool) : rasterizer{liverpool} {}

    [[nodiscard]] bool IsHDRSupported() const override {
        return false;
    }
    void SetHDR(bool) override {}
    void SetGamma(float) override {}

    void RegisterDisplayBuffer(const Libraries::VideoOut::BufferAttributeGroup&, VAddr) override {}
    PresentFrame* PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                               VAddr) override {
        g_stats.width.store(attribute.attrib.width, std::memory_order_relaxed);
        g_stats.height.store(attribute.attrib.height, std::memory_order_relaxed);
        g_stats.flips.fetch_add(1, std::memory_order_relaxed);
        has_frame.store(true, std::memory_order_release);
        return &frame;
    }
    PresentFrame* PrepareBlankFrame(bool) override {
        g_stats.blank_flips.fetch_add(1, std::memory_order_relaxed);
        return &blank;
    }
    PresentFrame* PrepareLastFrame() override {
        return has_frame.load(std::memory_order_acquire) ? &frame : nullptr;
    }
    void Present(PresentFrame*, bool, bool) override {}
    void RetireFrame(PresentFrame*) override {}
    void ReportCompilerStats() override {}

private:
    NullRasterizer rasterizer;
    NullFrame frame;
    NullFrame blank;
    std::atomic<bool> has_frame{false};
};

} // namespace

const NullStats& NullRendererStats() {
    return g_stats;
}

std::unique_ptr<PresenterBackend> CreateNullPresenter(AmdGpu::Liverpool* liverpool) {
    return std::make_unique<NullPresenter>(liverpool);
}

} // namespace VideoCore
