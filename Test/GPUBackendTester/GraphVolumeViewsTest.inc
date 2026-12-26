// All successful cases use the ordinary shader parameter and graph submission paths.
namespace graph_volume_test
{
    using graph_allocation_test::Require;
    using Graph = castl::shared_ptr<GPUGraph>;

    struct Shape
    {
        uint32_t width, height, depth, levels, mip, first, count;
        uint32_t W(uint32_t level) const { return (std::max)(1u, width >> level); }
        uint32_t H(uint32_t level) const { return (std::max)(1u, height >> level); }
        uint32_t D(uint32_t level) const { return (std::max)(1u, depth >> level); }
        uint32_t Words(uint32_t level) const { return W(level) * H(level) * D(level); }
        uint32_t PatchCount() const { return count == UINT32_MAX ? D(mip) - first : count; }
        GPUTextureDescriptor Descriptor() const
        {
            return GPUTextureDescriptor::Create(width, height, ETextureFormat::E_R32_SFLOAT, ETextureType::e3D, depth, levels);
        }
    };

    enum class Invalid { None, First, Count, Mip, Sample };
    struct Volume
    {
        CRenderBackend& backend;
        TaskScheduler* scheduler;
        Shape shape;
        uint32_t seed;
        char const* name;
        Graph graph = castl::make_shared<GPUGraph>();
        ImageHandle image;
        BufferHandle output;

        Volume(CRenderBackend& b, TaskScheduler* s, Shape dims, uint32_t value, char const* label,
               castl::shared_ptr<GPUTexture> external = {})
            : backend(b), scheduler(s), shape(dims), seed(value), name(label),
              image(external ? ImageHandle(external) : ImageHandle(cacore::NameHash(label)))
        {
            if (!external) graph->AllocImage(image, shape.Descriptor());
            auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(shape.Words(0) + 2 * shape.Words(shape.mip), 4),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
            Require(bool(buffer), "missing volume output buffer");
            output = BufferHandle(buffer);
            std::cout << "[volume] case=" << name << " external=" << bool(external) << " width=" << shape.width
                << " height=" << shape.height << " depth=" << shape.depth << " mips=" << shape.levels << " mip=" << shape.mip
                << " first=" << shape.first << " count=" << shape.count << " seed=" << seed
                << " image=" << (external ? reinterpret_cast<uintptr_t>(external.get()) : image.GetKey().GetHash())
                << " output=" << reinterpret_cast<uintptr_t>(buffer.get()) << std::endl;
        }

        void Write(uint32_t mip, uint32_t first, uint32_t slices, uint32_t value, GPUTextureView view)
        {
            auto params = backend.CreateShaderStruct(CANAME("VolumeWriteData"));
            Require(params && params->Parameters(), "volume writer lacks reflected parameter layout");
            params->SetImage(CANAME("destination"), image, view)
                .SetValue(CANAME("width"), shape.W(mip)).SetValue(CANAME("height"), shape.H(mip))
                .SetValue(CANAME("first"), first).SetValue(CANAME("slices"), slices).SetValue(CANAME("seed"), value);
            graph->Comp(ComputeBatch::New(false).Dispatch({CAPATH("Shaders/Test/TestVolumeWrite")}, "fillVolume",
                (shape.W(mip) + 3) / 4, (shape.H(mip) + 3) / 4, (slices + 1) / 2, {{CANAME("volumeWrite"), params}}));
        }

        void Read(uint32_t mip, uint32_t lod, uint32_t offset, GPUTextureView view)
        {
            auto params = backend.CreateShaderStruct(CANAME("VolumeReadData"));
            Require(params && params->Parameters(), "volume reader lacks reflected parameter layout");
            params->SetImage(CANAME("source"), image, view).SetBuffer(CANAME("result"), output)
                .SetValue(CANAME("width"), shape.W(mip)).SetValue(CANAME("height"), shape.H(mip))
                .SetValue(CANAME("depth"), shape.D(mip)).SetValue(CANAME("lod"), lod).SetValue(CANAME("offset"), offset);
            graph->Comp(ComputeBatch::New(false).Dispatch({CAPATH("Shaders/Test/TestVolumeRead")}, "readVolume",
                (shape.W(mip) + 3) / 4, (shape.H(mip) + 3) / 4, (shape.D(mip) + 1) / 2, {{CANAME("volumeRead"), params}}));
        }

        void Run(Invalid invalid)
        {
            auto const mip = shape.mip;
            if (invalid != Invalid::None)
            {
                auto view = GPUTextureView::Create(mip, 1, 0, 1);
                if (invalid == Invalid::Sample)
                {
                    Write(mip, 0, shape.D(mip), seed, GPUTextureView::Create(mip, 1, 0, 0));
                    Read(mip, 0, 0, view);
                }
                else
                {
                    if (invalid == Invalid::First) view.baseLayer = shape.D(mip);
                    if (invalid == Invalid::Count) { view.baseLayer = 1; view.layerCount = shape.D(mip); }
                    if (invalid == Invalid::Mip) view.baseMip = shape.levels;
                    Write(mip, 0, 1, seed, view);
                }
            }
            else
            {
                Write(0, 0, shape.D(0), seed, GPUTextureView::Create(0, 1, 0, UINT32_MAX));
                Write(mip, 0, shape.D(mip), seed + 3001, GPUTextureView::Create(mip, 1, 0, 0));
                Write(mip, shape.first, shape.PatchCount(), seed + 9001,
                    GPUTextureView::Create(mip, 1, shape.first, shape.count));
                // Absolute and relative SRV LODs must address the same target mip.
                auto full = GPUTextureView::Create(0, UINT32_MAX, 0, UINT32_MAX);
                Read(0, 0, 0, full);
                Read(mip, mip, shape.Words(0), full);
                Read(mip, 0, shape.Words(0) + shape.Words(mip), GPUTextureView::Create(mip, 1, 0, 0));
            }
            auto const r = ExecuteGraphDeferred(backend, scheduler, graph);
            std::cout << "[volume] result=" << name << " status=" << int(r.status) << " error=" << int(r.error)
                << " submissions=" << r.submissions << " mask=" << r.submittedMask << " signaled=" << r.signaledMask
                << " direct=" << r.points.Value(EGPUQueueType::eDirect) << " compute=" << r.points.Value(EGPUQueueType::eCompute)
                << " copy=" << r.points.Value(EGPUQueueType::eCopy) << " generation=" << r.points.generation
                << " present=" << r.presentAttempts << std::endl;
            if (invalid != Invalid::None)
            {
                Require(r.status == GraphStatus::Rejected && r.error == GraphError::Validation && !r.submissions &&
                        !r.submittedMask && !r.signaledMask && !r.completedMask && r.points.Empty() && !r.presentAttempts,
                        "invalid volume view was not rejected before submission");
                return;
            }
            Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions &&
                    r.submittedMask == r.signaledMask && !r.points.Empty() && !r.presentAttempts,
                    "missing successful volume submission");
            Require(WaitGraphPoints(backend, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete,
                    "volume completion wait failed");
            std::vector<uint32_t> actual(shape.Words(0) + 2 * shape.Words(mip), UINT32_MAX);
            auto bytes = std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size()*sizeof(uint32_t));
            auto readback = backend.Readback(output, bytes);
            Require(bool(readback), "volume result readback rejected");
            readback->Wait();
            Require(readback->IsReady(), "volume result readback incomplete");
            std::ofstream file(std::string(name) + ".u32", std::ios::binary);
            file.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
            file.close();
            Require(file.good(), "could not save volume readback");
            size_t index = 0;
            for (uint32_t level : {0u, mip, mip})
                for (uint32_t z = 0; z < shape.D(level); ++z)
                    for (uint32_t y = 0; y < shape.H(level); ++y)
                        for (uint32_t x = 0; x < shape.W(level); ++x)
                        {
                            bool const patched = z >= shape.first && z < shape.first + shape.PatchCount();
                            uint32_t const expected = seed + (level ? (patched ? 9001u : 3001u) : 0u)
                                + x + 257u * y + 65537u * z;
                            if (actual[index++] != expected)
                                throw std::runtime_error(std::string(name) + " wrong volume word " + std::to_string(index-1));
                        }
            std::cout << "[volume] read=" << name << " words=" << actual.size() << " ready=1" << std::endl;
        }
    };
}

void TestGraphVolumeViews(TestContext& ctx)
{
    using namespace graph_volume_test;
    Require(ctx.backendName == "d3d12", "volume fixture requires D3D12");
    auto scheduler = ctx.pThreadManager->NewScheduler();
    auto& b = *ctx.pGPUBackend;
    Shape const cube{8,8,8,4,1,1,2}, odd{9,5,11,4,1,2,2}, deep{3,2,35,6,3,2,UINT32_MAX};
    Volume(b,scheduler.get(),cube,53,"invalid-first").Run(Invalid::First);
    Volume(b,scheduler.get(),cube,59,"cube").Run(Invalid::None);
    Volume(b,scheduler.get(),odd,71,"invalid-count").Run(Invalid::Count);
    Volume(b,scheduler.get(),odd,73,"odd").Run(Invalid::None);
    Volume(b,scheduler.get(),deep,79,"invalid-mip").Run(Invalid::Mip);
    Volume(b,scheduler.get(),deep,83,"deep").Run(Invalid::None);
    Volume(b,scheduler.get(),cube,89,"invalid-srv").Run(Invalid::Sample);
    Volume(b,scheduler.get(),cube,97,"cube-retry").Run(Invalid::None);
    auto external = b.CreateGPUTexture(odd.Descriptor(), ETextureAccessType::eSampled | ETextureAccessType::eUnorderedAccess);
    Require(bool(external), "external volume unavailable");
    auto writer = b.CreateShaderStruct(CANAME("VolumeWriteData"));
    Require(writer && writer->Parameters(), "external parameter block unavailable");
    bool rejected = false;
    try { writer->SetImage(CANAME("destination"), ImageHandle(external), GPUTextureView::Create(odd.mip, 1, odd.D(odd.mip), 1)); }
    catch (std::invalid_argument const& e) { rejected = true; std::cout << "[volume] immediate=invalid-first reason=" << e.what() << std::endl; }
    Require(rejected, "invalid external volume slice was accepted");
    Volume(b,scheduler.get(),odd,101,"external",external).Run(Invalid::None);
}
