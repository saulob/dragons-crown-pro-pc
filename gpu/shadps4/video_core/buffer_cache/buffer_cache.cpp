// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <chrono>
#include <array>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <magic_enum/magic_enum.hpp>
#include "dcp_copy_pool.h"
#include "dcp_milestone.h"
#include "dcp_present.h"
#include "dcp_toggles.h"
#include "common/alignment.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

#include <vk_mem_alloc.h>

namespace VideoCore {

static constexpr size_t GDS_BUFFER_SIZE = 64_KB;
static constexpr size_t STREAM_BUFFER_SIZE = 128_MB;
static constexpr size_t COMMITTED_STREAM_BUFFER_SIZE = 32_MB;

static constexpr auto ARENA_USAGE =
    vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst |
    vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
    vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eVertexBuffer |
    vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;

std::optional<u32> FindMemoryType(const vk::PhysicalDeviceMemoryProperties& properties,
                                  vk::MemoryPropertyFlags wanted, u32 memory_type_bits) {
    for (u32 i = 0; i < properties.memoryTypeCount; ++i) {
        if (((memory_type_bits >> i) & 1) == 0) {
            continue;
        }
        const auto flags = properties.memoryTypes[i].propertyFlags;
        if ((flags & wanted) == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

BufferCache::BufferCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         Vulkan::Runtime& runtime_, AmdGpu::Liverpool* liverpool_,
                         TextureCache& texture_cache_, PageManager& tracker)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_},
      staging_pool{runtime_.GetStagingPool()}, liverpool{liverpool_},
      memory{Core::Memory::Instance()}, texture_cache{texture_cache_},
      memory_tracker{std::make_unique<MemoryTracker>(tracker)},
      stream_buffer{instance, scheduler, MemoryType::Stream,
                    instance_.GetCompatDecision().committed_arenas ? COMMITTED_STREAM_BUFFER_SIZE
                                                                   : STREAM_BUFFER_SIZE},
      gds_buffer{instance, 0, GDS_BUFFER_SIZE, MemoryType::Stream, "GDS Buffer"},
      memory_semaphore{instance} {
    committed_arenas = instance.GetCompatDecision().committed_arenas;
    if (committed_arenas) {
        arena_page_bits = COMMITTED_ARENA_PAGE_BITS;
        const auto memory_properties = instance.GetPhysicalDevice().getMemoryProperties();
        u64 device_local_heap = 0;
        for (u32 i = 0; i < memory_properties.memoryHeapCount; ++i) {
            const auto& heap = memory_properties.memoryHeaps[i];
            if (heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
                device_local_heap = std::max<u64>(device_local_heap, heap.size);
            }
        }
        committed_budget = CommittedArenaBudget(device_local_heap);
        LOG_WARNING(Render_Vulkan, "No sparse buffers: committed arenas, {} MiB budget (heap {} MiB)",
                    committed_budget >> 20, device_local_heap >> 20);
    }
    while (arena_page_bits > MIN_ARENA_PAGE_BITS &&
           (u64{2} << arena_page_bits) > instance.GetMaxBufferSize()) {
        --arena_page_bits;
    }
    arena_page_size = u64{1} << arena_page_bits;
    num_arena_pages = u64{1} << (ADDRESS_SPACE_BITS - arena_page_bits);
    address_space.assign(num_arena_pages, nullptr);
    if (!committed_arenas && arena_page_bits != MAX_ARENA_PAGE_BITS) {
        LOG_INFO(Render_Vulkan, "Buffer arenas of {} MiB (driver buffer limit {} MiB)",
                 arena_page_size >> 20, instance.GetMaxBufferSize() >> 20);
    }
    const vk::BufferCreateInfo probe_ci = {
        .flags = committed_arenas ? vk::BufferCreateFlags{}
                                  : vk::BufferCreateFlagBits::eSparseBinding |
                                        vk::BufferCreateFlagBits::eSparseResidency,
        .size = arena_page_size,
        .usage = ARENA_USAGE,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    const vk::DeviceBufferMemoryRequirements req_info = {
        .pCreateInfo = &probe_ci,
    };
    const auto device = instance.GetDevice();
    const auto reqs = device.getBufferMemoryRequirements(req_info).memoryRequirements;
    const u64 min_block = committed_arenas ? COMMITTED_BLOCK_SIZE : MIN_BLOCK_SIZE;
    block_size = Common::AlignUp(std::max<u64>(reqs.alignment, min_block), reqs.alignment);
    ASSERT_MSG(std::popcount(block_size) == 1, "Sparse block size {} is not a power of 2",
               block_size);
    block_shift = std::bit_width(block_size) - 1;
    blocks_per_arena_page = arena_page_size / block_size;
    blocks_per_arena_page_shift = arena_page_bits - block_shift;
    arena_memory_type_index =
        FindMemoryType(instance.GetMemoryProperties(), vk::MemoryPropertyFlagBits::eDeviceLocal,
                       reqs.memoryTypeBits)
            .value();

    const u64 bda_pagetable_size =
        (blocks_per_arena_page * num_arena_pages) * sizeof(vk::DeviceAddress);
    fault_manager = std::make_unique<FaultManager>(instance, scheduler, *this, block_shift,
                                                   blocks_per_arena_page * num_arena_pages);
    bda_pagetable_buffer = std::make_unique<Buffer>(
        instance, 0, bda_pagetable_size, MemoryType::DeviceLocal, "BDA Page Table Buffer");
    runtime.FillBuffer(bda_pagetable_buffer.get(), 0u, bda_pagetable_size, 0u);
    // Its memory is undefined until filled, and every set bit is read as a page request.
    Buffer* const fault_buffer = fault_manager->GetFaultBuffer();
    runtime.FillBuffer(fault_buffer, 0u, fault_buffer->SizeBytes(), 0u);
    DCP_GPU_MILESTONE("Buffer cache initialized");
}

BufferCache::~BufferCache() = default;

void BufferCache::InvalidateMemory(VAddr device_addr, u64 size, bool assume_locks) {
    memory_tracker->InvalidateRegion(device_addr, size, [this, device_addr, size, assume_locks] {
        ReadMemory(device_addr, size, true, assume_locks);
    });
}

// dcp: games fill their per-frame buffers (constants, skinning output) sequentially, and a
// protection fault per 4 KiB page is expensive. A fault unprotects the aligned window around it
// instead; pages marked CPU-modified without being written only cost an upload when bound.
// Item: context = BufferCache, source = guest address, destination = host pointer, size,
// extra = the Buffer whose mapping holds the destination (flushed after the copy).
void BufferCache::RunGuestCopy(const DcpCopyPool::Item& item) {
    auto* cache = static_cast<BufferCache*>(item.context);
    auto* dst = reinterpret_cast<u8*>(item.destination);
    cache->memory->CopySparseMemory(item.source, dst, item.size);
    auto* buffer = reinterpret_cast<Buffer*>(item.extra);
    buffer->Flush(dst - buffer->mapped_data.data(), item.size);
}

// Small guest copies run on the recording thread (it spins for work: no wakeup, and it is
// idle most of the time); PoolSmallCopies (toggle 524288) batches them for the copy threads.
void BufferCache::SmallGuestCopy(const DcpCopyPool::Item& item) {
    // Only the recording thread may Record() or use its copy batch. A draw preparation worker
    // obtaining a buffer copies at once, before the buffer is returned: recording from a worker
    // while the GPU thread handed its chunk to the recorder writes into a null chunk, and a
    // worker's thread-local copy batch could stay unflushed.
    if (!scheduler.OwnsRecording() && scheduler.IsRecordingDeferred()) {
        item.run(item);
        return;
    }
    if (scheduler.IsRecordingDeferred() && !DcpToggle::Disabled(DcpToggle::PoolSmallCopies)) {
        scheduler.RecordHostCopy([item] { item.run(item); });
        return;
    }
    DcpCopyPool::QueueCopy(item);
}

void BufferCache::ExtendWriteFault(VAddr device_addr) {
    static constexpr u64 window = 256 * 1024;
    if (window <= TRACKER_BYTES_PER_PAGE || DcpToggle::Disabled(DcpToggle::FaultWindow)) {
        return;
    }
    memory_tracker->ExtendWriteFault(Common::AlignDown(device_addr, window), window);
}

void BufferCache::ReadMemory(VAddr device_addr, u64 size, bool is_write, bool assume_locks) {
    if (size == 0) {
        return;
    }
    const auto flush_request = [this, device_addr, size, is_write] {
        const u64 first_block = device_addr >> block_shift;
        const u64 last_block = (device_addr + size - 1) >> block_shift;
        constexpr u64 WindowSize = 512_KB;

        if (committed_arenas) {
            // Do not allocate or merge arenas merely to read back guest memory.
            const u64 first_page = first_block >> blocks_per_arena_page_shift;
            const u64 last_page = last_block >> blocks_per_arena_page_shift;
            const Buffer* prev_arena = nullptr;
            for (u64 page = first_page; page <= last_page; ++page) {
                const Buffer* arena = address_space[page];
                if (!arena || arena == prev_arena) {
                    continue;
                }
                prev_arena = arena;
                const VAddr arena_end = arena->cpu_addr + arena->size_bytes;
                const VAddr req_start = std::max<VAddr>(device_addr, arena->cpu_addr);
                const VAddr req_end = std::min<VAddr>(device_addr + size, arena_end);
                if (req_start >= req_end) {
                    continue;
                }
                const VAddr window_start =
                    std::max<VAddr>(Common::AlignDown(req_start, WindowSize), arena->cpu_addr);
                const VAddr window_end = std::min<VAddr>(
                    std::max<VAddr>(window_start + WindowSize, req_end), arena_end);
                DownloadMemory(arena, window_start, window_end - window_start);
            }
        } else {
            const auto* arena = GetArena(first_block, last_block);

            // GPU-modified ranges come as many small scattered islands,
            // so the download is widened to a window around the request
            const VAddr arena_end = arena->cpu_addr + arena->size_bytes;
            const VAddr window_start =
                std::max<VAddr>(Common::AlignDown(device_addr, WindowSize), arena->cpu_addr);
            const VAddr window_end = std::min<VAddr>(
                std::max<VAddr>(window_start + WindowSize, device_addr + size), arena_end);
            DownloadMemory(arena, window_start, window_end - window_start);
        }
        if (is_write) {
            memory_tracker->MarkRegionAsCpuModified(device_addr, size);
        }
    };
    if (assume_locks) {
        flush_request();
    } else {
        liverpool->SendCommand<true>(std::move(flush_request));
    }
}

void BufferCache::DownloadMemory(const Buffer* arena, VAddr device_addr, u64 size) {
    boost::container::small_vector<vk::BufferCopy, 1> copies;
    u64 total_size_bytes = 0;
    const VAddr arena_base = arena->cpu_addr;
    memory_tracker->ForEachDownloadRange<false>(device_addr, size, [&](u64 address, u64 size) {
        const auto add_download = [&](VAddr start, VAddr end) {
            const u64 new_offset = start - arena_base;
            const u64 new_size = end - start;
            copies.push_back(vk::BufferCopy{
                .srcOffset = new_offset,
                .dstOffset = total_size_bytes,
                .size = new_size,
            });
            // Align up to avoid cache conflicts
            constexpr u64 align = 64ULL;
            constexpr u64 mask = ~(align - 1ULL);
            total_size_bytes += (new_size + align - 1) & mask;
        };
        gpu_modified_ranges.ForEachInRange(address, size, add_download);
        gpu_modified_ranges.Subtract(address, size);
    });
    if (total_size_bytes == 0) {
        return;
    }
    const auto download = staging_pool.Request(total_size_bytes, VideoCore::MemoryType::HostCached);
    for (auto& copy : copies) {
        copy.dstOffset += download.offset;
    }
    runtime.FlushBarriers();
    runtime.CopyBuffer(arena, download.buffer, copies);
    scheduler.Finish();

    download.buffer->Invalidate(download.offset, download.size);
    for (const auto& copy : copies) {
        auto* dst_addr = std::bit_cast<u8*>(arena_base + copy.srcOffset);
        memory->TryWriteBacking(dst_addr, download.mapped + (copy.dstOffset - download.offset),
                                copy.size);
    }
    memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
}

std::pair<const Buffer*, u64> BufferCache::ObtainBuffer(VAddr device_addr, u32 size,
                                                        bool is_written, bool is_texel_buffer) {
    texture_cache.ResolveReadbacks(device_addr, size, true, ReadbackSource::BufferObtain);
    // For read-only buffers use device local stream buffer to reduce renderpass breaks.
    if (!is_written && size <= STREAM_THRESHOLD && !IsRegionGpuModified(device_addr, size)) {
        // dcp: the guest data is copied on a copy thread, started now; submission and
        // guest-visible fences wait for it (Scheduler::WaitHostCopies).
        if (!stream_buffer.mapped_data.empty() &&
            !DcpToggle::Disabled(DcpToggle::DeferredStreamCopies)) {
            if (const auto offset = stream_buffer.Reserve(size, instance.UniformMinAlignment())) {
                SmallGuestCopy({
                    .run = &RunGuestCopy,
                    .context = this,
                    .source = device_addr,
                    .destination = reinterpret_cast<u64>(stream_buffer.mapped_data.data() + *offset),
                    .size = size,
                    .extra = reinterpret_cast<u64>(static_cast<Buffer*>(&stream_buffer)),
                });
                return {&stream_buffer, *offset};
            }
        }
        const auto [data, offset] = stream_buffer.Map(size, instance.UniformMinAlignment());
        memory->CopySparseMemory(device_addr, data, size);
        stream_buffer.Commit();
        return {&stream_buffer, offset};
    }
    const u64 first_block = device_addr >> block_shift;
    const u64 last_block = (device_addr + size - 1) >> block_shift;
    const auto* arena = GetArena(first_block, last_block);
    EnsureResident(arena, first_block, last_block);
    SynchronizeMemory(arena, device_addr, size, is_written, is_texel_buffer);
    if (is_written) {
        gpu_modified_ranges.Add(device_addr, size);
    }
    return {arena, arena->Offset(device_addr)};
}

std::pair<const Buffer*, u64> BufferCache::ObtainBufferForImage(VAddr device_addr, u32 size) {
    texture_cache.ResolveReadbacks(device_addr, size, true, ReadbackSource::BufferForImage);
    if (IsRegionGpuModified(device_addr, size)) {
        return ObtainBuffer(device_addr, size, false);
    }
    const auto staging = staging_pool.Request(size, VideoCore::MemoryType::HostUncached,
                                              instance.StorageMinAlignment());
    if (!DcpToggle::Disabled(DcpToggle::DeferredUploads)) {
        // dcp: texture data is copied on the copy threads (streaming: 100+ MB per frame);
        // the upload reads the staging only after submission, which waits for the copies.
        constexpr u64 Chunk = 1_MB;
        for (u64 offset = 0; offset < staging.size; offset += Chunk) {
            const DcpCopyPool::Item item{
                .run = &RunGuestCopy,
                .context = this,
                .source = device_addr + offset,
                .destination = reinterpret_cast<u64>(staging.mapped + offset),
                .size = std::min(Chunk, staging.size - offset),
                .extra = reinterpret_cast<u64>(staging.buffer),
            };
            if (staging.size < Chunk) {
                SmallGuestCopy(item);
            } else {
                DcpCopyPool::Async([item] { item.run(item); });
            }
        }
        return {staging.buffer, staging.offset};
    }
    memory->CopySparseMemory(device_addr, staging.mapped, staging.size);
    staging.Flush();
    return {staging.buffer, staging.offset};
}

bool BufferCache::IsRegionCpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionCpuModified(addr, size);
}

bool BufferCache::IsRegionGpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionGpuModified(addr, size);
}

void BufferCache::ProcessFaultBuffer() {
    fault_manager->ProcessFaultBuffer();
}

void BufferCache::ResolveFaults() {
    fault_manager->ResolveFaults();
}

void BufferCache::SynchronizeDmaBuffers() {
    for (const auto& range : resident_ranges) {
        const u64 page = range.start >> (arena_page_bits - block_shift);
        const VAddr device_addr = range.start << block_shift;
        const u64 size = (range.end - range.start) << block_shift;
        SynchronizeMemory(address_space[page], device_addr, size, false, false);
    }
}

void BufferCache::ReclaimRetiredArenas() {
    if (!committed_arenas || retired_arenas.empty()) {
        return;
    }
    auto* sem = scheduler.GetWorkSemaphore();
    sem->Refresh();
    replaced_arenas.Collect(
        [sem](u64 tick) { return sem->IsFree(tick); },
        [this](vk::Buffer handle, u64 size) {
            committed_bytes = committed_bytes >= size ? committed_bytes - size : 0;
            const auto it = std::ranges::find_if(
                retired_arenas, [handle](const std::unique_ptr<Buffer>& buf) {
                    return buf && buf->Handle() == handle;
                });
            if (it != retired_arenas.end()) {
                retired_arenas.erase(it);
            }
        });
}

const Buffer* BufferCache::NewArena(VAddr base, u64 size) {
    if (committed_arenas) {
        ReclaimRetiredArenas();
        while (committed_bytes + size > committed_budget) {
            const auto oldest = replaced_arenas.OldestRetiredTick();
            if (!oldest) {
                break;
            }
            scheduler.Wait(*oldest);
            ReclaimRetiredArenas();
        }
        committed_bytes += size;
        ASSERT_MSG(committed_bytes <= committed_budget,
                   "Committed buffer arenas need {} MiB, more than the {} MiB budget",
                   committed_bytes >> 20, committed_budget >> 20);
    }
    const auto type = committed_arenas ? MemoryType::DeviceLocal : MemoryType::Sparse;
    arenas.push_back(std::make_unique<Buffer>(instance, base, size, type));
    return arenas.back().get();
}

// Migrated sparse arenas share memory; committed ones are copied per source arena boundary.
// Must run before address_space is repointed.
void BufferCache::CarryArenaContents(const Buffer* arena, u64 first_block, u64 end_block) {
    resident_ranges.ForEachInRange(first_block, end_block, [&](const Backing& backing) {
        u64 cur = std::max(first_block, backing.start);
        const u64 finish = std::min(end_block, backing.end);
        while (cur < finish) {
            const u64 page = cur >> blocks_per_arena_page_shift;
            const Buffer* old = address_space[page];
            u64 chunk_end = std::min(finish, (page + 1) << blocks_per_arena_page_shift);
            while (chunk_end < finish &&
                   address_space[chunk_end >> blocks_per_arena_page_shift] == old) {
                const u64 next_page = (chunk_end >> blocks_per_arena_page_shift) + 1;
                chunk_end = std::min(finish, next_page << blocks_per_arena_page_shift);
            }
            if (old && old != arena) {
                const vk::BufferCopy copy{
                    .srcOffset = (cur << block_shift) - old->cpu_addr,
                    .dstOffset = (cur << block_shift) - arena->cpu_addr,
                    .size = (chunk_end - cur) << block_shift,
                };
                runtime.CopyBuffer(old, arena, std::span{&copy, 1});
            }
            PublishAddresses(arena, cur, chunk_end);
            cur = chunk_end;
        }
    });
}

void BufferCache::PublishAddresses(const Buffer* arena, u64 first_block, u64 end_block) {
    const u64 bytes = (end_block - first_block) * sizeof(vk::DeviceAddress);
    const auto staging = staging_pool.Request(bytes, MemoryType::HostUncached);
    auto* addresses = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
    for (u64 block = first_block; block < end_block; ++block) {
        *(addresses++) = arena->BufferDeviceAddress() + (block << block_shift) - arena->cpu_addr;
    }
    staging.Flush();
    const vk::BufferCopy copy{
        .srcOffset = staging.offset,
        .dstOffset = first_block * sizeof(vk::DeviceAddress),
        .size = bytes,
    };
    runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), std::span{&copy, 1});
}

const Buffer* BufferCache::GetArena(u64 first_block, u64 last_block) {
    const u64 first_page = first_block >> blocks_per_arena_page_shift;
    const u64 last_page = last_block >> blocks_per_arena_page_shift;

    if (committed_arenas) {
        const Buffer* uniform = address_space[first_page];
        bool all_same = true;
        for (u64 p = first_page + 1; p <= last_page; ++p) {
            if (address_space[p] != uniform) {
                all_same = false;
                break;
            }
        }
        if (all_same) {
            if (!uniform) {
                const u64 total_size = (last_page - first_page + 1) << arena_page_bits;
                ASSERT_MSG(total_size <= instance.GetMaxBufferSize(),
                           "Committed buffer arena {} MiB exceeds device maxBufferSize {} MiB",
                           total_size >> 20, instance.GetMaxBufferSize() >> 20);
                const Buffer* new_arena = NewArena(first_page << arena_page_bits, total_size);
                for (u64 p = first_page; p <= last_page; ++p) {
                    address_space[p] = new_arena;
                }
                return new_arena;
            }
            return uniform;
        }

        // Expand merge range to cover the full span of every touched existing arena.
        u64 merge_first_page = first_page;
        u64 merge_last_page = last_page;
        boost::container::small_vector<const Buffer*, 8> old_arenas;
        for (u64 p = first_page; p <= last_page; ++p) {
            if (const Buffer* a = address_space[p]) {
                const u64 a_first = a->cpu_addr >> arena_page_bits;
                const u64 a_last = ((a->cpu_addr + a->size_bytes) >> arena_page_bits) - 1;
                merge_first_page = std::min(merge_first_page, a_first);
                merge_last_page = std::max(merge_last_page, a_last);
                if (std::ranges::find(old_arenas, a) == old_arenas.end()) {
                    old_arenas.push_back(a);
                }
            }
        }

        const u64 merge_addr = merge_first_page << arena_page_bits;
        const u64 total_size = (merge_last_page - merge_first_page + 1) << arena_page_bits;
        ASSERT_MSG(total_size <= instance.GetMaxBufferSize(),
                   "Merged committed arena {} MiB exceeds device maxBufferSize {} MiB",
                   total_size >> 20, instance.GetMaxBufferSize() >> 20);

        LOG_WARNING(Render, "Migrating committed arena ({} MiB across {} pages)",
                    total_size >> 20, merge_last_page - merge_first_page + 1);

        const u64 base_block = merge_addr >> block_shift;
        const u64 end_block = (merge_addr + total_size) >> block_shift;
        const Buffer* new_arena = NewArena(merge_addr, total_size);
        runtime.FlushBarriers();
        CarryArenaContents(new_arena, base_block, end_block);
        runtime.AccessBuffer(new_arena, 0, total_size, vk::PipelineStageFlagBits2::eTransfer,
                             vk::AccessFlagBits2::eTransferWrite);
        const u64 retire_tick = scheduler.CurrentTick();
        for (const Buffer* old : old_arenas) {
            replaced_arenas.Retire(old->Handle(), old->cpu_addr, old->size_bytes, retire_tick);
            const auto it = std::ranges::find_if(
                arenas, [old](const std::unique_ptr<Buffer>& buf) { return buf.get() == old; });
            if (it != arenas.end()) {
                retired_arenas.push_back(std::move(*it));
                arenas.erase(it);
            }
        }
        for (u64 p = merge_first_page; p <= merge_last_page; ++p) {
            address_space[p] = new_arena;
        }
        return new_arena;
    }

    ASSERT_MSG(last_page - first_page <= 1,
               "Buffer request cannot span more than two VA arena pages");

    const auto* first_arena = address_space[first_page];
    const auto* last_arena = address_space[last_page];
    if (first_arena == last_arena) {
        if (!first_arena) {
            const u64 base_block = Common::AlignDownPow2<u64>(first_block, blocks_per_arena_page);
            const u64 num_pages = last_page - first_page + 1;
            const auto* new_arena =
                NewArena(base_block << block_shift, num_pages << arena_page_bits);
            address_space[first_page] = new_arena;
            address_space[last_page] = new_arena;
        }
        return address_space[first_page];
    }

    LOG_WARNING(Render, "Migrating arena");

    const u64 first_addr = first_arena ? first_arena->cpu_addr : (first_page << arena_page_bits);
    const u64 first_size = first_arena ? first_arena->size_bytes : arena_page_size;
    const u64 last_size = last_arena ? last_arena->size_bytes : arena_page_size;

    const u64 base_block = first_addr >> block_shift;
    const u64 total_size = first_size + last_size;
    const u64 end_block = (first_addr + total_size) >> block_shift;
    const auto* new_arena = NewArena(first_addr, total_size);
    auto* bind = BindsForArena(new_arena);
    resident_ranges.ForEachInRange(base_block, end_block, [&](const Backing& backing) {
        const u64 start = std::max(base_block, backing.start);
        const u64 end = std::min(end_block, backing.end);
        bind->binds.push_back(vk::SparseMemoryBind{
            .resourceOffset = (start - base_block) << block_shift,
            .size = (end - start) << block_shift,
            .memory = backing.memory,
            .memoryOffset = backing.offset + ((start - backing.start) << block_shift),
        });
    });

    u64 base_page = first_addr >> arena_page_bits;
    for (u32 page = 0; page < (first_size >> arena_page_bits); ++page) {
        address_space[base_page + page] = new_arena;
    }
    base_page = last_page;
    for (u32 page = 0; page < (last_size >> arena_page_bits); ++page) {
        address_space[base_page + page] = new_arena;
    }
    return new_arena;
}

bool BufferCache::Relocate(vk::Buffer& handle, u64& offset) const {
    return replaced_arenas.Relocate(handle, offset, [this](u64 address) {
        const Buffer* now = address_space[address >> arena_page_bits];
        return std::pair<vk::Buffer, u64>{now->Handle(), now->cpu_addr};
    });
}

bool BufferCache::Relocate(const Buffer*& buffer, u64& offset) const {
    vk::Buffer handle = buffer->Handle();
    u64 moved = offset;
    if (!Relocate(handle, moved)) {
        return false;
    }
    buffer = address_space[(buffer->cpu_addr + offset) >> arena_page_bits];
    offset = moved;
    return true;
}

void BufferCache::EnsureResident(const Buffer* arena, u64 first_block, u64 last_block) {
    u32 resident_blocks{};
    IntervalList bind_ranges;
    resident_ranges.ForEachGap(first_block, last_block + 1, [&](u64 start, u64 end) {
        resident_blocks += end - start;
        bind_ranges.Add({start, end});
    });

    if (bind_ranges.Empty()) {
        return;
    }
    DcpStats::Timer timer{DcpStats::t_resident};

    if (committed_arenas) {
        for (const auto& range : bind_ranges) {
            Backing backing;
            backing.start = range.start;
            backing.end = range.end;
            // No memory of its own; offset 0 never satisfies CanMergeWith across arenas.
            backing.memory = nullptr;
            backing.offset = 0;
            resident_ranges.Add(backing);
            PublishAddresses(arena, range.start, range.end);
        }
        return;
    }

    const vk::MemoryAllocateInfo alloc_info = {
        .allocationSize = resident_blocks << block_shift,
        .memoryTypeIndex = arena_memory_type_index,
    };
    const auto [alloc_result, device_memory] = instance.GetDevice().allocateMemory(alloc_info);
    ASSERT_MSG(alloc_result == vk::Result::eSuccess,
               "Failed to allocate {:#x} bytes of sparse arena memory (type {}, heap {}): vk::Result={}",
               alloc_info.allocationSize, alloc_info.memoryTypeIndex,
               instance.GetMemoryProperties().memoryTypes[alloc_info.memoryTypeIndex].heapIndex,
               vk::to_string(alloc_result));

    boost::container::small_vector<vk::BufferCopy, 8> copies;
    const auto staging =
        staging_pool.Request(resident_blocks * sizeof(vk::DeviceAddress), MemoryType::HostUncached);

    u64 memory_offset{};
    ArenaBinds* binds = BindsForArena(arena);
    auto* bda_addrs = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
    u64 offset = staging.offset;
    for (const auto& range : bind_ranges) {
        Backing backing;
        backing.start = range.start;
        backing.end = range.end;
        backing.memory = device_memory;
        backing.offset = memory_offset;
        resident_ranges.Add(backing);

        LOG_INFO(Render, "Making range start={}, end={} resident", backing.start, backing.end);

        const auto& bind = binds->binds.emplace_back(vk::SparseMemoryBind{
            .resourceOffset = (range.start << block_shift) - arena->cpu_addr,
            .size = (range.end - range.start) << block_shift,
            .memory = device_memory,
            .memoryOffset = memory_offset,
        });
        memory_offset += bind.size;

        for (u32 block = 0; block < bind.size; block += block_size) {
            *(bda_addrs++) = arena->BufferDeviceAddress() + bind.resourceOffset + block;
        }
        const u64 copy_size = (backing.end - backing.start) * sizeof(vk::DeviceAddress);
        copies.emplace_back(offset, backing.start * sizeof(vk::DeviceAddress), copy_size);
        offset += copy_size;
    }

    staging.Flush();
    runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
}

bool BufferCache::SynchronizeMemory(const Buffer* arena, VAddr device_addr, u32 size,
                                    bool is_written, bool is_texel_buffer) {
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t total_size_bytes{};
    const Buffer* src_buffer{};
    memory_tracker->ForEachUploadRange(
        device_addr, size, is_written,
        [&](u64 addr, u64 size) {
            copies.emplace_back(total_size_bytes, addr, size);
            total_size_bytes += size;
        },
        [&] { src_buffer = UploadCopies(arena, copies, total_size_bytes); });

    if (src_buffer) {
        runtime.CopyBuffer(src_buffer, arena, copies);
    }
    if (is_texel_buffer && !is_written) {
        return SynchronizeMemoryFromImage(arena, device_addr, size);
    }
    return false;
}

const Buffer* BufferCache::UploadCopies(const Buffer* arena, std::span<vk::BufferCopy> copies,
                                        size_t total_size_bytes) {
    if (copies.empty()) {
        return nullptr;
    }
    // Resolve before launching host copies: a copy-thread fault could deadlock submission.
    for (const auto& copy : copies) {
        texture_cache.ResolveReadbacks(copy.dstOffset, copy.size, true, ReadbackSource::BufferUpload);
    }
    DcpStats::buffer_upload_bytes.fetch_add(total_size_bytes, std::memory_order_relaxed);
    const auto staging = staging_pool.Request(total_size_bytes, MemoryType::HostUncached);
    // dcp: the guest memory is copied into staging on the copy threads, started now in
    // groups of about 1 MiB; submission and guest-visible fences wait for them
    // (Scheduler::WaitHostCopies).
    if (!DcpToggle::Disabled(DcpToggle::DeferredUploads) && total_size_bytes < 1_MB) {
        // Small uploads join the calling thread's batch.
        for (auto& copy : copies) {
            SmallGuestCopy({
                .run = &RunGuestCopy,
                .context = this,
                .source = copy.dstOffset,
                .destination = reinterpret_cast<u64>(staging.mapped + copy.srcOffset),
                .size = copy.size,
                .extra = reinterpret_cast<u64>(staging.buffer),
            });
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
        }
        return staging.buffer;
    }
    if (!DcpToggle::Disabled(DcpToggle::DeferredUploads)) {
        struct HostCopy {
            VAddr source;
            u8* destination;
            u64 size;
        };
        using Group = boost::container::small_vector<HostCopy, 8>;
        auto group = std::make_shared<Group>();
        u64 group_bytes = 0;
        const auto launch = [&] {
            DcpCopyPool::Async([group, memory = memory, staging] {
                for (const auto& copy : *group) {
                    memory->CopySparseMemory(copy.source, copy.destination, copy.size);
                }
                staging.Flush();
            });
        };
        for (auto& copy : copies) {
            group->push_back({copy.dstOffset, staging.mapped + copy.srcOffset, copy.size});
            group_bytes += copy.size;
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
            if (group_bytes >= 1_MB) {
                launch();
                group = std::make_shared<Group>();
                group_bytes = 0;
            }
        }
        if (!group->empty()) {
            launch();
        }
        return staging.buffer;
    }
    const auto copy = [&](std::size_t i) {
        memory->CopySparseMemory(copies[i].dstOffset, staging.mapped + copies[i].srcOffset,
                                 copies[i].size);
    };
    if (total_size_bytes >= 2_MB && copies.size() > 1) {
        DcpCopyPool::ParallelFor(copies.size(), copy);
    } else {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copy(i);
        }
    }
    for (auto& copy : copies) {
        copy.srcOffset += staging.offset;
        copy.dstOffset -= arena->cpu_addr;
    }
    staging.Flush();
    return staging.buffer;
}

bool BufferCache::SynchronizeMemoryFromImage(const Buffer* arena, VAddr device_addr, u32 size) {
    if (auto type = texture_cache.IsMeta(device_addr)) {
        if (*type == TextureCache::MetaType::HTile) {
            static constexpr u32 ZmaskUncompressed = 0xf;
            runtime.FillBuffer(arena, arena->Offset(device_addr), size, ZmaskUncompressed);
            return true;
        } else if (*type == TextureCache::MetaType::CMask) {
            // dcp: color images are always fully expanded on the host, so every 4-bit CMask
            // tile code reads as 0xF (uncompressed: the color in memory is valid). A game reading
            // CMask through buffers would otherwise treat stale tiles as fast-cleared.
            runtime.FillBuffer(arena, arena->Offset(device_addr), size, 0xFFFFFFFFu);
            return true;
        } else {
            // Once per type: a game can read metadata through buffers every frame.
            static std::atomic<u32> warned{0};
            const u32 bit = 1u << static_cast<u32>(*type);
            if (!(warned.fetch_or(bit) & bit)) {
                LOG_WARNING(Render_Vulkan, "Unhandled metadata type {} (reported once)",
                            magic_enum::enum_name(*type));
            }
        }
    }
    // dcp: most texel buffers alias no image; remember misses until images change.
    const u64 generation = texture_cache.RegistryGeneration();
    auto& miss = image_miss_cache[((device_addr >> 6) ^ size * 0x9E3779B1u) % image_miss_cache.size()];
    if (miss.address == device_addr && miss.size == size && miss.generation == generation &&
        !DcpToggle::Disabled(DcpToggle::TextureBindingMemo)) {
        return false;
    }
    const ImageId image_id = texture_cache.FindImageFromRange(device_addr, size);
    if (!image_id) {
        miss = {device_addr, size, generation};
        return false;
    }
    // dcp: the lookups above only read what the texture binding helper leaves alone; the
    // copy below changes image state, so the helper finishes first.
    runtime.BeforeImageAccess();
    Image& image = texture_cache.GetImage(image_id);
    ASSERT_MSG(device_addr == image.info.guest_address,
               "Texel buffer aliases image subresources {:x} : {:x}", device_addr,
               image.info.guest_address);
    const u64 arena_offset = arena->Offset(device_addr);
    boost::container::small_vector<vk::BufferImageCopy, 8> buffer_copies;
    for (u32 mip = 0; mip < image.info.resources.levels; mip++) {
        const auto& mip_info = image.info.mips_layout[mip];
        const u32 width = std::max(image.info.size.width >> mip, 1u);
        const u32 height = std::max(image.info.size.height >> mip, 1u);
        const u32 depth = std::max(image.info.size.depth >> mip, 1u);
        if (arena_offset + mip_info.offset + mip_info.size > arena->size_bytes) {
            break;
        }
        buffer_copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip_info.offset,
            .bufferRowLength = mip_info.pitch,
            .bufferImageHeight = mip_info.height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = mip,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
    }
    if (buffer_copies.empty()) {
        return false;
    }
    auto& tile_manager = texture_cache.GetTileManager();
    tile_manager.TileImage(image, buffer_copies, arena, arena_offset);
    return true;
}

void BufferCache::SubmitPendingArenaBinds(Vulkan::SubmitInfo& info) {
    ReclaimRetiredArenas();
    if (pending_binds.empty()) {
        return;
    }

    std::vector<vk::SparseBufferMemoryBindInfo> buffer_binds;
    buffer_binds.reserve(pending_binds.size());

    for (const auto& binds : pending_binds) {
        buffer_binds.emplace_back(vk::SparseBufferMemoryBindInfo{
            .buffer = binds.arena->Handle(),
            .bindCount = static_cast<u32>(binds.binds.size()),
            .pBinds = binds.binds.data(),
        });
    }

    const u64 signal_tick = memory_semaphore.NextTick();
    const auto signal_sema = memory_semaphore.Handle();

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .signalSemaphoreValueCount = 1u,
        .pSignalSemaphoreValues = &signal_tick,
    };

    const vk::BindSparseInfo sparse_info = {
        .pNext = &timeline_si,
        .bufferBindCount = static_cast<u32>(buffer_binds.size()),
        .pBufferBinds = buffer_binds.data(),
        .signalSemaphoreCount = 1u,
        .pSignalSemaphores = &signal_sema,
    };

    info.AddWait(signal_sema, signal_tick);
    auto submit_result = instance.GetGraphicsQueue().bindSparse(sparse_info);
    if (submit_result == vk::Result::eErrorDeviceLost) {
        DcpPresent::ReportDeviceLost("sparse bind");
    }
    ASSERT_MSG(submit_result != vk::Result::eErrorDeviceLost, "Device lost during submit");

    pending_binds.clear();
}

} // namespace VideoCore
