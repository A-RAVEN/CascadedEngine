// CPU graph construction control for the isolated binding-table measurements.
#include <GPUGraph.h>
#include <chrono>

namespace
{
    using namespace graphics_backend;

    // No backend or reflection is needed to measure shared ownership.
    struct EmptyBlock final : ShaderStruct
    {
        using Key = cacore::NameHash;
        Key type{"test"};
        castl::shared_ptr<ShaderStruct> CloneBlock(ShaderChildSnapshot const&) const override
        {
            return castl::make_shared<EmptyBlock>();
        }
        Key const& GetStructTypeName() const override { return type; }
        void SetValueInternal(Key const&, void const*, uint32_t, uint32_t) override {}
        void SetImageInternal(Key const&, ImageHandle const&, GPUTextureView const&, uint32_t) override {}
        void SetBufferInternal(Key const&, BufferHandle const&, uint32_t) override {}
        void SetSamplerInternal(Key const&, TextureSamplerDescriptor const&, uint32_t) override {}
        void SetStructInternal(Key const&, castl::shared_ptr<ShaderStruct> const&, uint32_t) override {}
    };
}

// CPU wall time through teardown, with either a single batch or a batch per draw.
// The benchmark compares setter implementations across builds of the same fixture.
extern "C" __declspec(dllexport) int64_t GraphBindingBuild(uint32_t count, uint32_t width, int split) noexcept
{
    using namespace graphics_backend;
    using namespace std::chrono;
    try
    {
        castl::shared_ptr<ShaderStruct> block = castl::make_shared<EmptyBlock>();
        const BufferHandle buffer(cacore::NameHash("vertices"));
        const cacore::HashObj<VertexInputsDescriptor> layout(VertexInputsDescriptor::Create(12, {
            VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION"))}));
        castl::vector<cacore::NameHash> names;
        for (uint32_t k = 0; k < width; ++k)
            names.emplace_back(std::to_string(k).c_str());
        auto start = steady_clock::now();
        {
            GPUGraph graph;
            auto pass = RenderPass::New(ImageHandle(CANAME("color")),
                AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)));
            for (uint32_t b = 0; b < (split ? count : 1); ++b)
            {
                auto batch = DrawCallBatch::New();
                for (auto const& key : names)
                    batch.VertexStream(key, layout).SetParam(key, block);
                for (uint32_t i = 0; i < (split ? 1 : count); ++i)
                {
                    auto draw = DrawCall::New();
                    for (auto const& key : names) draw.SetVertexBuffer(key, buffer);
                    batch.DrawCall(draw.Draw(3));
                }
                pass.Batch(batch);
            }
            graph.Rast(pass);
            auto const& batches = graph.GetRenderPasses().front().GetDrawCallBatches();
            if (batches.size() != (split ? count : 1)) return -1;
            for (auto const& batch : batches)
            {
                if (batch.shaderStructs.size() != width || batch.m_VertexInputDescs.size() != width ||
                    batch.m_DrawCalls.size() != (split ? 1 : count)) return -2;
                for (auto const& draw : batch.m_DrawCalls)
                    if (draw.GetVertexBuffers().size() != width) return -3;
            }
        }
        return duration_cast<nanoseconds>(steady_clock::now() - start).count();
    }
    catch (...) { return -4; }
}
