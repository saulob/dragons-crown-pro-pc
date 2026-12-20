// Vertex input of the Vulkan renderer (Issue #84), without a GPU: the renderer's own functions choose the mode, key and
// describe pipelines from V# tables in memory, check cached ones and emit the Vulkan calls, which spies record.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/serdes.h"
#include "shader_recompiler/specialization.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_vertex_input_emit.h"
#include "video_core/renderer_vulkan/vk_vertex_input_state.h"

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

// Normally the loader's: this test links the video core without it.
extern "C" {
std::uint64_t runtime_disabled_optimizations = 0;
}

namespace {

using namespace Vulkan;
using namespace Vulkan::VertexInputRoute;
using AmdGpu::DataFormat;
using AmdGpu::NumberFormat;
using Shader::Gcn::FetchShaderData;
using Shader::Gcn::VertexAttribute;
using SerializedInputs = GraphicsPipeline::SerializationSupport;

int g_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

constexpr std::array kModes{Mode::Dynamic, Mode::DynamicStrides, Mode::Fixed};
constexpr u32 kTableSgpr = 2;

struct Input {
    DataFormat data;
    NumberFormat number;
    u32 stride;
    u32 elements;
};

// Issue #84, dragons_crown_pro_008.log: the menu overlay (vs bea3ccf1) and a sprite (vs 0a17e81a).
const std::vector<Input> kOverlay{{DataFormat::Format32_32_32, NumberFormat::Float, 32, 2},
                                  {DataFormat::Format8_8_8_8, NumberFormat::Uint, 32, 4}};
const std::vector<Input> kSprite{{DataFormat::Format32_32_32, NumberFormat::Float, 32, 3},
                                 {DataFormat::Format8_8_8_8, NumberFormat::Uint, 32, 4},
                                 {DataFormat::Format32_32, NumberFormat::Float, 32, 2}};

/// A vertex stage whose V# table is in this process, as the guest keeps it: user data holds the table's address.
struct Stage {
    std::array<AmdGpu::Buffer, MaxVertexBufferCount> table{};
    std::array<u32, 16> user_data{};
    std::unique_ptr<Shader::Info> info = std::make_unique<Shader::Info>();
    FetchShaderData fetch;

    explicit Stage(const std::vector<Input>& inputs) {
        const auto address = reinterpret_cast<u64>(table.data());
        std::memcpy(&user_data[kTableSgpr], &address, sizeof(address));
        info->user_data = user_data;
        fetch.attributes.resize(inputs.size());
        for (u32 i = 0; i < inputs.size(); ++i) {
            Write(i, inputs[i]);
            fetch.attributes[i] = VertexAttribute{.semantic = u8(i),
                                                  .dest_vgpr = u8(4 + i * 4),
                                                  .num_elements = u8(inputs[i].elements),
                                                  .sgpr_base = u8(kTableSgpr),
                                                  .dword_offset = u8(i * 4),
                                                  .instance_data = 0,
                                                  .inst_offset = 0};
        }
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    void Write(u32 index, const Input& input) {
        auto& buffer = table[index];
        buffer = {};
        buffer.base_address = 0x10000 + index * 0x100;
        buffer.stride = input.stride;
        buffer.num_records = 64;
        buffer.data_format = u32(input.data);
        buffer.num_format = u32(input.number);
    }

    GraphicsPipelineKey Key(Mode mode, bool worker = false) const {
        GraphicsPipelineKey key{};
        CHECK(WriteKey(fetch, *info, mode, worker, key));
        return key;
    }

    SerializedInputs Describe(Mode mode, const GraphicsPipelineKey& key, const StepRates& rates = {},
                              bool divisor_supported = true) const {
        SerializedInputs sdata{};
        DescribeFixedInputs(fetch, *info, mode, key, rates, divisor_supported, sdata);
        return sdata;
    }
};

u64 Hash(const GraphicsPipelineKey& key) {
    return std::hash<GraphicsPipelineKey>{}(key);
}

bool SamePipeline(const GraphicsPipelineKey& a, const GraphicsPipelineKey& b) {
    CHECK((a == b) == (Hash(a) == Hash(b)));
    return a == b;
}

void TestSelection() {
    const Device x2_45{true, kQualcommVendorId, kQualcommProprietaryDriverId, "Qualcomm(R) Adreno(TM) X2-45 GPU"};
    const Device others[] = {
        {true, kQualcommVendorId, 8, "Qualcomm(R) Adreno(TM) X1-85 GPU"},
        {true, 0x10de, 4, "NVIDIA GeForce RTX 4070"},
        {true, 0x1002, 1, "AMD Radeon RX 580"},
        {true, 0x8086, 5, "Intel(R) Arc(TM) A770 Graphics"},
        {false, kQualcommVendorId, 8, "Adreno (TM) 830"},
        {false, kQualcommVendorId, 18, "Turnip Adreno (TM) 830"},
        {false, kQualcommVendorId, 18, "Turnip Adreno X2-45"},
        {false, 0x1002, 3, "AMD Custom GPU 0405 (RADV VANGOGH)"},
        {false, 0x13b5, 9, "Mali-G720"},
        {false, 0x13b5, 20, "Mali-G76 (PanVK)"},
    };
    // Automatic: fixed on the affected GPU only. Elsewhere the device decides, exactly as before the workaround.
    for (const bool extension : {false, true}) {
        for (const bool strides : {false, true}) {
            const Mode by_device = extension ? Mode::Dynamic : strides ? Mode::DynamicStrides : Mode::Fixed;
            CHECK(Resolve(Choose(x2_45, ""), extension, strides) == Mode::Fixed);
            for (const Device& device : others) {
                CHECK(Resolve(Choose(device, ""), extension, strides) == by_device);
                CHECK(Resolve(Choose(device, "dynamic"), extension, strides) == by_device);
                CHECK(Resolve(Choose(device, "static"), extension, strides) == Mode::Fixed);
                CHECK(std::string(CacheSuffix(Choose(device, ""))).empty());
            }
            // The override wins over the workaround, never over a missing extension.
            CHECK(Resolve(Choose(x2_45, "dynamic"), extension, strides) == by_device);
            for (const char* unknown : {"Dynamic", "DYNAMIC", " dynamic", "dynamic ", "0", "1", "auto", "staticdynamic"}) {
                CHECK(!IsKnownRequest(unknown));
                CHECK(Resolve(Choose(x2_45, unknown), extension, strides) == Mode::Fixed);
                CHECK(Resolve(Choose(others[0], unknown), extension, strides) == by_device);
            }
        }
    }
    CHECK(IsKnownRequest("") && IsKnownRequest("static") && IsKnownRequest("dynamic"));
    CHECK(CacheSuffix(Choose(x2_45, "")) == std::string(kCacheSuffix));
    CHECK(CacheSuffix(Choose(others[0], "static")) == std::string(kCacheSuffix));
    CHECK(std::string(CacheSuffix(Choose(x2_45, "dynamic"))).empty());

    const Driver driver{0x5143, 0x44050001, 8, 0x80200000};
    const auto line = [&](std::string_view requested, bool extension) {
        const Choice choice = Choose(x2_45, requested);
        return Describe(choice, Resolve(choice, extension, true), requested, driver);
    };
    CHECK(line("", true) == "GPU: vertex input static (Qualcomm Adreno X2-45 Windows driver), device 0x5143:0x44050001, "
                            "driver id 8 version 0x80200000");
    CHECK(line("dynamic", true).starts_with("GPU: vertex input dynamic (DCP_VERTEX_INPUT), "));
    CHECK(line("dynamic", false).starts_with(
        "GPU: vertex input static (VK_EXT_vertex_input_dynamic_state unavailable), "));
    CHECK(line("fast", true).starts_with(
        "GPU: vertex input static (Qualcomm Adreno X2-45 Windows driver; unknown DCP_VERTEX_INPUT value ignored), "));
}

void TestKey() {
    const Stage overlay{kOverlay};
    const auto fixed = overlay.Key(Mode::Fixed);
    CHECK(fixed.vertex_buffer_formats[0] == vk::Format::eR32G32B32Sfloat);
    CHECK(fixed.vertex_buffer_formats[1] == vk::Format::eR8G8B8A8Uint);
    CHECK(fixed.static_state.vertex_buffer_strides[0] == 32 && fixed.static_state.vertex_buffer_strides[1] == 32);
    for (u32 i = 2; i < MaxVertexBufferCount; ++i) {
        CHECK(fixed.vertex_buffer_formats[i] == vk::Format::eUndefined);
        CHECK(fixed.static_state.vertex_buffer_strides[i] == 0);
    }
    CHECK(SamePipeline(overlay.Key(Mode::Dynamic), GraphicsPipelineKey{}));
    const auto strides = overlay.Key(Mode::DynamicStrides);
    CHECK(strides.vertex_buffer_formats == fixed.vertex_buffer_formats);
    CHECK(strides.static_state.vertex_buffer_strides == GraphicsPipelineKey{}.static_state.vertex_buffer_strides);

    // Only the state a mode keeps in the pipeline may tell two pipelines apart.
    const auto differs = [&](u32 index, const Input& input, Mode mode) {
        Stage changed{kOverlay};
        changed.Write(index, input);
        return !SamePipeline(overlay.Key(mode), changed.Key(mode));
    };
    for (u32 index = 0; index < kOverlay.size(); ++index) {
        Input stride = kOverlay[index];
        stride.stride = 36;
        Input format = kOverlay[index];
        format.data = DataFormat::Format32_32;
        format.number = NumberFormat::Float;
        CHECK(differs(index, stride, Mode::Fixed) && differs(index, format, Mode::Fixed));
        CHECK(!differs(index, stride, Mode::DynamicStrides) && differs(index, format, Mode::DynamicStrides));
        CHECK(!differs(index, stride, Mode::Dynamic) && !differs(index, format, Mode::Dynamic));
    }
    const Input unorm{DataFormat::Format8_8_8_8, NumberFormat::Unorm, 32, 4};
    CHECK(differs(1, unorm, Mode::Fixed) && differs(1, unorm, Mode::DynamicStrides));

    // Where the streams are, and how long, never makes a second pipeline.
    Stage moved{kOverlay};
    moved.table[0].base_address = 0x7654320;
    moved.table[1].num_records = 9999;
    moved.table[1].dst_sel_x = 5;
    for (const Mode mode : kModes) {
        CHECK(SamePipeline(overlay.Key(mode), moved.Key(mode)));
        CHECK(SamePipeline(overlay.Key(mode), overlay.Key(mode)));
    }

    // A disabled attribute keeps its own place in the key.
    Stage first_off{kSprite}, last_off{kSprite};
    first_off.table[0] = {};
    last_off.table[2] = {};
    CHECK(!SamePipeline(first_off.Key(Mode::Fixed), last_off.Key(Mode::Fixed)));
    CHECK(last_off.Key(Mode::Fixed).vertex_buffer_formats[2] == vk::Format::eUndefined);
    CHECK(first_off.Key(Mode::Fixed).vertex_buffer_formats[1] == vk::Format::eR8G8B8A8Uint);

    // Full table: the last slot counts as much as the first.
    const std::vector<Input> full(MaxVertexBufferCount, kOverlay[0]);
    const Stage all{full};
    Stage last_stride{full};
    last_stride.table[MaxVertexBufferCount - 1].stride = 16;
    CHECK(!SamePipeline(all.Key(Mode::Fixed), last_stride.Key(Mode::Fixed)));

    // A V# the guest is still writing leaves the draw to the GPU thread.
    Stage torn{kOverlay};
    torn.Write(1, {DataFormat::Format8_8_8_8, NumberFormat::Float, 32, 4});
    GraphicsPipelineKey key{};
    CHECK(!WriteKey(torn.fetch, *torn.info, Mode::Fixed, true, key));
    CHECK(!WriteKey(torn.fetch, *torn.info, Mode::DynamicStrides, true, key));
    CHECK(WriteKey(torn.fetch, *torn.info, Mode::Dynamic, true, key));
}

void TestPreparedReuse() {
    for (const Mode mode : kModes) {
        Stage stage{kOverlay};
        const auto key = stage.Key(mode, true);
        CHECK(MatchesKey(stage.fetch, *stage.info, mode, key));
        CHECK(MatchesKey(std::nullopt, *stage.info, mode, key));

        stage.table[1].base_address = 0x9000;
        CHECK(MatchesKey(stage.fetch, *stage.info, mode, key));
        stage.table[1].stride = 24;
        CHECK(MatchesKey(stage.fetch, *stage.info, mode, key) == (mode != Mode::Fixed));
        stage.Write(1, kOverlay[1]);
        CHECK(MatchesKey(stage.fetch, *stage.info, mode, key));
        stage.Write(0, {DataFormat::Format32_32, NumberFormat::Float, 32, 2});
        CHECK(MatchesKey(stage.fetch, *stage.info, mode, key) == (mode == Mode::Dynamic));
        // An unknown format is a mismatch, not an assertion.
        stage.Write(0, {DataFormat::Format8_8_8_8, NumberFormat::Float, 32, 2});
        CHECK(MatchesKey(stage.fetch, *stage.info, mode, key) == (mode == Mode::Dynamic));
    }
}

// Two fetch shaders are the same permutation only when they read the same data.
void TestFetchIdentity() {
    const Stage stage{kOverlay};
    Shader::StageSpecialization base{};
    base.info = stage.info.get();
    base.runtime_info.sw_stage = Shader::SwStage::Vertex;
    base.runtime_info.hw_stage = Shader::HwStage::Vertex;
    base.fetch_shader_data = stage.fetch;
    const auto changed = [&](auto&& edit) {
        Shader::StageSpecialization other = base;
        edit(other);
        return !(base == other);
    };
    const auto attribute = [&](auto field, u8 value) {
        return changed([&](auto& spec) { spec.fetch_shader_data->attributes[1].*field = value; });
    };
    CHECK(!changed([](auto&) {}));
    CHECK(attribute(&VertexAttribute::semantic, 7) && attribute(&VertexAttribute::dest_vgpr, 1));
    CHECK(attribute(&VertexAttribute::num_elements, 1) && attribute(&VertexAttribute::sgpr_base, 8));
    CHECK(attribute(&VertexAttribute::dword_offset, 12) && attribute(&VertexAttribute::instance_data, 1));
    CHECK(attribute(&VertexAttribute::inst_offset, 4));
    CHECK(attribute(&VertexAttribute::data_format, u8(DataFormat::Format32)));
    CHECK(attribute(&VertexAttribute::num_format, u8(NumberFormat::Float)));
    CHECK(changed([](auto& spec) { spec.fetch_shader_data->attributes.pop_back(); }));
    CHECK(changed([](auto& spec) { spec.fetch_shader_data.reset(); }));
    CHECK(changed([](auto& spec) { spec.runtime_info.sw.vs.step_rate_0 ^= 3; }));

    // What those three fields change: the stream's offset and format, in the key and in the draw.
    Stage typed{kOverlay};
    typed.fetch.attributes[1].data_format = u8(DataFormat::Format32);
    typed.fetch.attributes[1].num_format = u8(NumberFormat::Float);
    typed.fetch.attributes[1].inst_offset = 8;
    CHECK(typed.fetch.attributes[1].GetSharp(*typed.info).base_address == typed.table[1].base_address + 8);
    CHECK(typed.Key(Mode::Fixed).vertex_buffer_formats[1] == vk::Format::eR32Sfloat);

    // A compiler snapshot returns each attribute's own V#, also for attributes that differ only there.
    Stage twins{kOverlay};
    twins.fetch.attributes[1] = twins.fetch.attributes[0];
    twins.fetch.attributes[1].inst_offset = 16;
    Shader::Gcn::FetchShaderSnapshot snapshot{.info = twins.info.get(), .fetch = twins.fetch};
    for (const auto& attrib : twins.fetch.attributes) {
        snapshot.buffers.push_back(attrib.GetSharp(*twins.info));
    }
    const u64 base_address = twins.table[0].base_address;
    twins.table = {};
    const Shader::Gcn::ScopedFetchShaderSnapshot scoped{snapshot};
    CHECK(twins.fetch.attributes[0].GetSharp(*twins.info).base_address == base_address);
    CHECK(twins.fetch.attributes[1].GetSharp(*twins.info).base_address == base_address + 16);
}

void TestDescriptions() {
    Stage stage{kSprite};
    const auto key = stage.Key(Mode::Fixed);
    // The guest rewrites its V#s between the key and the pipeline: the pipeline stays the one the key names.
    stage.Write(1, {DataFormat::Format32_32, NumberFormat::Float, 12, 2});
    const auto sdata = stage.Describe(Mode::Fixed, key);
    CHECK(sdata.vertex_attributes.size() == 3 && sdata.vertex_bindings.size() == 3 && sdata.divisors.empty());
    constexpr std::array formats{vk::Format::eR32G32B32Sfloat, vk::Format::eR8G8B8A8Uint, vk::Format::eR32G32Sfloat};
    for (u32 i = 0; i < 3; ++i) {
        CHECK(sdata.vertex_attributes[i] == (vk::VertexInputAttributeDescription{i, i, formats[i], 0}));
        CHECK(sdata.vertex_bindings[i] == (vk::VertexInputBindingDescription{i, 32, vk::VertexInputRate::eVertex}));
    }
    CHECK(StoredInputsFit(stage.fetch, Mode::Fixed, key, sdata));
    const auto dynamic = stage.Describe(Mode::Dynamic, stage.Key(Mode::Dynamic));
    CHECK(dynamic.vertex_attributes.empty() && dynamic.vertex_bindings.empty());

    // Instance rates: the divisor extension, and the stride of 0 that stands in for divisor 0 without it.
    Stage instanced{kSprite};
    instanced.fetch.attributes[1].instance_data = VertexAttribute::OverStepRate0;
    instanced.fetch.attributes[2].instance_data = VertexAttribute::Plain;
    const auto rate_key = instanced.Key(Mode::Fixed);
    const auto with = instanced.Describe(Mode::Fixed, rate_key, {.rate_0 = 4, .rate_1 = 9}, true);
    CHECK(with.divisors.size() == 2 && with.divisors[0].binding == 1 && with.divisors[0].divisor == 4);
    CHECK(with.divisors[1].binding == 2 && with.divisors[1].divisor == 1);
    CHECK(with.vertex_bindings[0].inputRate == vk::VertexInputRate::eVertex);
    CHECK(with.vertex_bindings[1].inputRate == vk::VertexInputRate::eInstance && with.vertex_bindings[1].stride == 32);
    const auto without = instanced.Describe(Mode::Fixed, rate_key, {}, false);
    CHECK(without.divisors.empty() && without.vertex_bindings[1].stride == 0 && without.vertex_bindings[2].stride == 32);
    CHECK(StoredInputsFit(instanced.fetch, Mode::Fixed, rate_key, without));
    CHECK(without.vertex_attributes[1].format == vk::Format::eR8G8B8A8Uint);

    const vk::VertexInputBindingDescription2EXT first_only{.inputRate = vk::VertexInputRate::eInstance, .divisor = 0};
    const vk::VertexInputBindingDescription2EXT per_vertex{.inputRate = vk::VertexInputRate::eVertex, .divisor = 1};
    CHECK(StreamStride(first_only, 32, false) == 0 && StreamStride(first_only, 32, true) == 32);
    CHECK(StreamStride(per_vertex, 32, false) == 32);
}

Serialization::Archive Reopen(Serialization::Archive& ar) {
    return Serialization::Archive{ar.TakeOff()};
}

template <typename T>
bool Corrupt(T&& read) {
    try {
        read();
    } catch (const Serialization::CorruptData&) {
        return true;
    }
    return false;
}

void TestCache() {
    for (const auto& inputs : {kOverlay, kSprite, std::vector<Input>{}}) {
        for (const Mode written : kModes) {
            const Stage stage{inputs};
            const auto key = stage.Key(written);
            const auto sdata = stage.Describe(written, key);
            Serialization::Archive out;
            key.Serialize(out);
            sdata.Serialize(out);
            stage.fetch.Serialize(out);

            auto in = Reopen(out);
            GraphicsPipelineKey loaded{};
            SerializedInputs loaded_inputs{};
            std::optional<FetchShaderData> fetch{std::in_place};
            CHECK(loaded.Deserialize(in) && loaded_inputs.Deserialize(in) && fetch->Deserialize(in));
            CHECK(SamePipeline(loaded, key) && *fetch == stage.fetch);
            CHECK(std::ranges::equal(loaded_inputs.vertex_attributes, sdata.vertex_attributes));
            CHECK(std::ranges::equal(loaded_inputs.vertex_bindings, sdata.vertex_bindings));

            // Another mode never takes it, unless the shader has no vertex input at all.
            for (const Mode reader : kModes) {
                CHECK(StoredInputsFit(fetch, reader, loaded, loaded_inputs) == (reader == written || inputs.empty()));
            }
        }
    }

    const Stage stage{kOverlay};
    const std::optional<FetchShaderData> fetch{stage.fetch};
    const auto key = stage.Key(Mode::Fixed);
    const auto good = stage.Describe(Mode::Fixed, key);
    const auto rejected = [&](auto&& edit) {
        SerializedInputs bad = good;
        edit(bad);
        return !StoredInputsFit(fetch, Mode::Fixed, key, bad);
    };
    CHECK(rejected([](auto& s) { s.vertex_attributes[1].format = vk::Format::eR32G32Sfloat; }));
    CHECK(rejected([](auto& s) { s.vertex_attributes[1].location = 5; }));
    CHECK(rejected([](auto& s) { s.vertex_attributes[1].binding = 0; }));
    CHECK(rejected([](auto& s) { s.vertex_bindings[0].stride = 16; }));
    CHECK(rejected([](auto& s) { s.vertex_bindings[0].binding = 1; }));
    CHECK(rejected([](auto& s) { s.vertex_attributes.pop_back(); }));
    CHECK(rejected([](auto& s) { s.vertex_bindings.clear(); }));
    CHECK(!StoredInputsFit(std::nullopt, Mode::Fixed, key, good));

    Serialization::Archive out;
    good.Serialize(out);
    std::vector<u8> bytes = out.TakeOff();
    Serialization::Archive cut{std::vector<u8>(bytes.begin(), bytes.begin() + 100)};
    SerializedInputs loaded{};
    CHECK(Corrupt([&] { loaded.Deserialize(cut); }));
    Serialization::Archive short_key{std::vector<u8>(sizeof(GraphicsPipelineKey) - 1)};
    GraphicsPipelineKey loaded_key{};
    CHECK(Corrupt([&] { loaded_key.Deserialize(short_key); }));
    // A count past the fixed capacity is refused before anything walks the entries.
    constexpr size_t kCountAt = sizeof(vk::VertexInputAttributeDescription) * MaxVertexBufferCount;
    static_assert(sizeof(good.vertex_attributes) == kCountAt + sizeof(size_t));
    size_t count = 0;
    std::memcpy(&count, bytes.data() + kCountAt, sizeof(count));
    CHECK(count == 2);
    count = 4096;
    std::memcpy(bytes.data() + kCountAt, &count, sizeof(count));
    Serialization::Archive oversized{std::move(bytes)};
    SerializedInputs refused{};
    CHECK(Corrupt([&] { refused.Deserialize(oversized); }));
}

struct Commands {
    u32 layouts = 0, binds = 0, binds2 = 0;
    std::vector<VkVertexInputBindingDescription2EXT> bindings;
    std::vector<VkVertexInputAttributeDescription2EXT> attributes;
    std::vector<VkBuffer> buffers;
    std::vector<VkDeviceSize> offsets, sizes, strides;
} g_commands;

VKAPI_ATTR void VKAPI_CALL OnSetVertexInput(VkCommandBuffer, uint32_t binding_count,
                                            const VkVertexInputBindingDescription2EXT* bindings,
                                            uint32_t attribute_count,
                                            const VkVertexInputAttributeDescription2EXT* attributes) {
    ++g_commands.layouts;
    g_commands.bindings.assign(bindings, bindings + binding_count);
    g_commands.attributes.assign(attributes, attributes + attribute_count);
}

VKAPI_ATTR void VKAPI_CALL OnBindVertexBuffers(VkCommandBuffer, uint32_t first, uint32_t count, const VkBuffer* buffers,
                                               const VkDeviceSize* offsets) {
    CHECK(first == 0);
    ++g_commands.binds;
    g_commands.buffers.assign(buffers, buffers + count);
    g_commands.offsets.assign(offsets, offsets + count);
}

VKAPI_ATTR void VKAPI_CALL OnBindVertexBuffers2(VkCommandBuffer, uint32_t first, uint32_t count,
                                                const VkBuffer* buffers, const VkDeviceSize* offsets,
                                                const VkDeviceSize* sizes, const VkDeviceSize* strides) {
    CHECK(first == 0);
    ++g_commands.binds2;
    g_commands.buffers.assign(buffers, buffers + count);
    g_commands.offsets.assign(offsets, offsets + count);
    g_commands.sizes.assign(sizes, sizes + count);
    g_commands.strides.assign(strides, strides + count);
}

void InstallSpies() {
    VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdSetVertexInputEXT = &OnSetVertexInput;
    VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBindVertexBuffers = &OnBindVertexBuffers;
    VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBindVertexBuffers2 = &OnBindVertexBuffers2;
}

const vk::CommandBuffer kCommandBuffer{reinterpret_cast<VkCommandBuffer>(u64{0x1000})};

void TestCommands() {
    CHECK(PipelineDynamicState(Mode::Dynamic, true) == vk::DynamicState::eVertexInputEXT);
    CHECK(PipelineDynamicState(Mode::Dynamic, false) == vk::DynamicState::eVertexInputEXT);
    CHECK(PipelineDynamicState(Mode::DynamicStrides, true) == vk::DynamicState::eVertexInputBindingStride);
    CHECK(!PipelineDynamicState(Mode::DynamicStrides, false));
    CHECK(!PipelineDynamicState(Mode::Fixed, true) && !PipelineDynamicState(Mode::Fixed, false));

    const std::array buffers{vk::Buffer{reinterpret_cast<VkBuffer>(u64{0x10})},
                             vk::Buffer{reinterpret_cast<VkBuffer>(u64{0x20})}};
    const std::array<vk::DeviceSize, 2> offsets{64, 76}, sizes{128, 256}, strides{32, 24};
    for (const Mode mode : kModes) {
        g_commands = {};
        BindStreams(kCommandBuffer, mode, {buffers, offsets, sizes, strides});
        const bool with_strides = mode == Mode::DynamicStrides;
        CHECK(g_commands.binds == (with_strides ? 0u : 1u) && g_commands.binds2 == (with_strides ? 1u : 0u));
        CHECK(g_commands.buffers.size() == 2 && g_commands.buffers[1] == VkBuffer(buffers[1]));
        CHECK(g_commands.offsets == (std::vector<VkDeviceSize>{64, 76}));
        CHECK(g_commands.strides == (with_strides ? std::vector<VkDeviceSize>{32, 24} : std::vector<VkDeviceSize>{}));
        CHECK(g_commands.sizes == (with_strides ? std::vector<VkDeviceSize>{128, 256} : std::vector<VkDeviceSize>{}));
    }

    g_commands = {};
    SetLayout(kCommandBuffer, {}, {}); // a draw without vertex input clears the previous one
    CHECK(g_commands.layouts == 1 && g_commands.bindings.empty() && g_commands.attributes.empty());
}

/// The layout the GPU would use for a draw: the pipeline's, or what the command buffer set last.
struct Layout {
    std::vector<VkFormat> formats;
    std::vector<u64> strides;
    bool operator==(const Layout&) const = default;
};

// Frames of alternating draws through key, lookup, creation, descriptions and commands: every draw must end with the
// layout its own V#s describe, from a bounded set of pipelines, also when they come back from the cache.
void TestSequences() {
    std::vector<Input> narrow = kOverlay, reinterpreted = kOverlay;
    narrow[0].stride = narrow[1].stride = 24;
    reinterpreted[1] = {DataFormat::Format32, NumberFormat::Float, 32, 1};
    Stage overlay{kOverlay}, sprite{kSprite}, stride{narrow}, format{reinterpreted};
    struct Draw {
        Stage* stage;
        u64 shader;
        AmdGpu::PrimitiveType prim;
    };
    const Draw draws[] = {
        {&sprite, 1, AmdGpu::PrimitiveType::TriangleFan},  {&overlay, 2, AmdGpu::PrimitiveType::QuadList},
        {&stride, 2, AmdGpu::PrimitiveType::QuadList},     {&overlay, 2, AmdGpu::PrimitiveType::QuadList},
        {&format, 2, AmdGpu::PrimitiveType::QuadList},     {&sprite, 1, AmdGpu::PrimitiveType::TriangleFan},
        {&overlay, 2, AmdGpu::PrimitiveType::TriangleFan}, {&overlay, 2, AmdGpu::PrimitiveType::QuadList},
    };
    const auto expected = [](const Stage& stage) {
        Layout out;
        for (const auto& attrib : stage.fetch.attributes) {
            const auto buffer = attrib.GetSharp(*stage.info);
            out.formats.push_back(VkFormat(LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt())));
            out.strides.push_back(buffer.GetStride());
        }
        return out;
    };
    for (const Mode mode : kModes) {
        std::unordered_map<GraphicsPipelineKey, SerializedInputs> pipelines;
        u32 created = 0, wrong = 0, rejected = 0;
        for (u32 frame = 0; frame < 64; ++frame) {
            if (frame == 32) { // the process restarts and reads its pipelines back
                std::unordered_map<GraphicsPipelineKey, SerializedInputs> reloaded;
                for (const auto& [key, sdata] : pipelines) {
                    Serialization::Archive out;
                    key.Serialize(out);
                    sdata.Serialize(out);
                    auto in = Reopen(out);
                    GraphicsPipelineKey loaded{};
                    SerializedInputs inputs{};
                    loaded.Deserialize(in);
                    inputs.Deserialize(in);
                    const Stage& stage = loaded.stage_hashes[0] == 1 ? sprite : overlay;
                    rejected += StoredInputsFit(stage.fetch, mode, loaded, inputs) ? 0u : 1u;
                    reloaded.emplace(loaded, inputs);
                }
                pipelines = std::move(reloaded);
            }
            for (const Draw& draw : draws) {
                auto key = draw.stage->Key(mode);
                key.stage_hashes[0] = draw.shader;
                key.prim_type = draw.prim;
                const auto [it, is_new] = pipelines.try_emplace(key);
                if (is_new) {
                    it->second = draw.stage->Describe(mode, key);
                    ++created;
                }
                VertexInputs<vk::VertexInputAttributeDescription2EXT> attributes;
                VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
                VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
                std::vector<vk::Buffer> buffers;
                std::vector<vk::DeviceSize> offsets, sizes, strides;
                for (const auto& attrib : draw.stage->fetch.attributes) {
                    const auto buffer = attrib.GetSharp(*draw.stage->info);
                    AppendInput(attrib, LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt()),
                                buffer.GetStride(), {}, true, attributes, bindings, divisors);
                    buffers.push_back(vk::Buffer{reinterpret_cast<VkBuffer>(u64{0x10})});
                    offsets.push_back(buffer.base_address);
                    sizes.push_back(buffer.GetSize());
                    strides.push_back(buffer.GetStride());
                }
                g_commands = {};
                if (mode == Mode::Dynamic) {
                    SetLayout(kCommandBuffer, {bindings.data(), bindings.size()}, {attributes.data(), attributes.size()});
                }
                BindStreams(kCommandBuffer, mode, {buffers, offsets, sizes, strides});

                Layout used;
                if (mode == Mode::Dynamic) {
                    for (const auto& attribute : g_commands.attributes) used.formats.push_back(attribute.format);
                    for (const auto& binding : g_commands.bindings) used.strides.push_back(binding.stride);
                } else {
                    for (const auto& attribute : it->second.vertex_attributes) {
                        used.formats.push_back(VkFormat(attribute.format));
                    }
                    if (mode == Mode::Fixed) {
                        for (const auto& binding : it->second.vertex_bindings) used.strides.push_back(binding.stride);
                    } else {
                        used.strides = g_commands.strides;
                    }
                }
                wrong += used == expected(*draw.stage) ? 0u : 1u;
            }
        }
        // Sprite, and the overlay shader as a quad and a fan; then one more per format, and per stride when fixed.
        const u32 distinct = mode == Mode::Dynamic ? 3 : mode == Mode::DynamicStrides ? 4 : 5;
        CHECK(wrong == 0 && rejected == 0);
        CHECK(created == distinct && pipelines.size() == distinct);
    }
}

void Group(const char* name, void (*test)()) {
    const int before = g_failures;
    test();
    std::printf("GROUP|vertex-input-%s|%s\n", name, g_failures == before ? "PASS" : "FAIL");
}

} // namespace

int main() {
    InstallSpies();
    Group("selection", TestSelection);
    Group("key", TestKey);
    Group("prepared-reuse", TestPreparedReuse);
    Group("fetch-identity", TestFetchIdentity);
    Group("descriptions", TestDescriptions);
    Group("cache", TestCache);
    Group("commands", TestCommands);
    Group("sequences", TestSequences);
    if (g_failures) {
        std::printf("vertex input tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("vertex input tests: all passed\n");
    return 0;
}
