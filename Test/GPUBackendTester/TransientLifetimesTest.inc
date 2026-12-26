// Paired graphs differ only in the order of production and consumption.
// Every producer reads an external buffer that each consumer subsequently writes.
namespace transient_lifetimes
{
    using transient_fixture::Now;
    using transient_fixture::Number;
    using transient_fixture::Narrow;
    using transient_fixture::Require;

    struct Work
    {
        CRenderBackend& backend;
        bool image, chain, detail;
        uint32_t width, height, count, seed, rep;
        castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
        BufferHandle token, result, vertices;
        std::vector<ImageHandle> images;
        std::vector<BufferHandle> buffers;
        uint32_t words = 0, totalWords = 0, passes = 0;
        uint64_t sum = 0, weighted = 0, mismatches = 0;
        uint32_t finalToken = 0;

        BufferHandle External(uint32_t capacity)
        {
            auto ptr = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(capacity, 4),
                EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eUnorderedAccess | EBufferUsage::eStructuredBuffer);
            Require(bool(ptr), "lifetime external allocation failed");
            return BufferHandle(ptr);
        }

        static uintptr_t Identity(BufferHandle const& handle)
        {
            return reinterpret_cast<uintptr_t>(handle.GetExternalManagedBuffer().get());
        }

        void Compute(ShaderInfo const& shader, char const* kernel, cacore::NameHash const& name,
                     castl::shared_ptr<ShaderStruct> const& params)
        {
            uint32_t gx = image ? (width + 7) / 8 : (words + 63) / 64;
            uint32_t gy = image ? (height + 7) / 8 : 1;
            Require(gx && gy && gx <= 65535 && gy <= 65535, "lifetime dispatch exceeds queue limits");
            graph->Comp(ComputeBatch::New(false).Dispatch(shader, kernel, gx, gy, 1, {{name, params}}));
        }

        void Operation(uint32_t i, bool producer)
        {
            if (detail)
                std::cout << "[F-LIFE] event=op rep=" << rep << " pass=" << passes
                    << " role=" << (producer ? "produce" : "consume") << " id=" << i << " local="
                    << (image ? images[i].GetKey().GetHash() : buffers[i].GetKey().GetHash())
                    << " vertex=" << (image && producer ? Identity(vertices) : 0)
                    << " token=" << Identity(token) << " result=" << Identity(result)
                    << " wordOffset=" << uint64_t(i) * words << " words=" << words << '\n';
            ++passes;
        }

        void Produce(uint32_t i)
        {
            if (image)
            {
                auto params = backend.CreateShaderStruct(CANAME("LifetimeImageWrite"));
                Require(bool(params), "missing image producer parameters");
                params->SetBuffer(CANAME("token"), token).SetValue(CANAME("width"), width).SetValue(CANAME("ordinal"), i);
                auto layout = VertexInputsDescriptor::Create(3 * sizeof(float), {
                    VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION"))}, false);
                graph->Rast(RenderPass::New(images[i], AttachmentConfig::Clear(
                    GraphicsClearValue::ClearColor(0,0,0,0), EAttachmentStoreOp::eStore))
                    .SetShaderInfo({CAPATH("Shaders/Test/TestTransientLifetimeImageWrite")}).SetParam(CANAME("imageWrite"), params)
                    .Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
                        .DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertices).Draw(3))));
            }
            else
            {
                auto params = backend.CreateShaderStruct(CANAME("LifetimeBufferWrite"));
                Require(bool(params), "missing buffer producer parameters");
                params->SetBuffer(CANAME("token"), token).SetBuffer(CANAME("localBuffer"), buffers[i])
                    .SetValue(CANAME("words"), words).SetValue(CANAME("ordinal"), i);
                Compute({CAPATH("Shaders/Test/TestTransientLifetimeBufferWrite")}, "produce", CANAME("bufferWrite"), params);
            }
            Operation(i, true);
        }

        void Consume(uint32_t i)
        {
            auto params = backend.CreateShaderStruct(image ? CANAME("LifetimeImageRead") : CANAME("LifetimeBufferRead"));
            Require(bool(params), "missing lifetime consumer parameters");
            params->SetBuffer(CANAME("token"), token).SetBuffer(CANAME("result"), result)
                .SetValue(CANAME("ordinal"), i).SetValue(CANAME("terminal"), uint32_t(i + 1 == count));
            if (image)
            {
                params->SetImage(CANAME("localImage"), images[i], GPUTextureView::CreateDefaultForRenderTarget()).SetValue(CANAME("width"), width).SetValue(CANAME("height"), height);
                Compute({CAPATH("Shaders/Test/TestTransientLifetimeImageRead")}, "consume", CANAME("imageRead"), params);
            }
            else
            {
                params->SetBuffer(CANAME("localBuffer"), buffers[i]).SetValue(CANAME("words"), words);
                Compute({CAPATH("Shaders/Test/TestTransientLifetimeBufferRead")}, "consume", CANAME("bufferRead"), params);
            }
            Operation(i, false);
        }

        void Build()
        {
            words = Narrow(uint64_t(width) * height);
            totalWords = Narrow(uint64_t(words) * count);
            Require(seed && uint64_t(seed) + count < (1u << 24), "seed/ordinal cannot be represented exactly as float");
            token = External(1);
            result = External(totalWords);
            graph->ScheduleData(token, &seed, sizeof(seed));
            if (image)
            {
                std::array<std::array<float, 3>, 3> data{{{{-1,-1,.5f}}, {{3,-1,.5f}}, {{-1,3,.5f}}}};
                auto v = backend.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst, 3, sizeof(data[0]));
                Require(bool(v), "missing lifetime vertex buffer");
                vertices = BufferHandle(v);
                graph->ScheduleData(vertices, data);
            }
            for (uint32_t i = 0; i < count; ++i)
            {
                auto name = "lifetime-local-" + std::to_string(i);
                if (image)
                {
                    images.emplace_back(cacore::NameHash(name.c_str()));
                    graph->AllocImage(images.back(), GPUTextureDescriptor::Create(width, height, ETextureFormat::E_R32G32B32A32_SFLOAT));
                }
                else
                {
                    buffers.emplace_back(cacore::NameHash(name.c_str()));
                    graph->AllocBuffer(buffers.back(), GPUBufferDescriptor::Create(words, 4));
                }
            }
            for (uint32_t i = 0; i < count; ++i)
            {
                Produce(i);
                if (chain) Consume(i);
            }
            if (!chain) for (uint32_t i = 0; i < count; ++i) Consume(i);
        }

        void Read(BufferHandle const& handle, std::span<uint32_t> destination)
        {
            auto done = backend.Readback(handle, {reinterpret_cast<uint8_t*>(destination.data()), destination.size_bytes()});
            Require(bool(done), "lifetime readback rejected");
            done->Wait();
            Require(done->IsReady(), "lifetime readback incomplete");
        }

        void Check()
        {
            std::vector<uint32_t> actual(totalWords, UINT32_MAX);
            Read(result, actual);
            Read(token, {&finalToken, 1});
            for (uint32_t i = 0; i < count; ++i)
                for (uint32_t j = 0; j < words; ++j)
                {
                    uint64_t pos = uint64_t(i) * words + j;
                    uint32_t expected = seed + i + j;
                    if (image) expected &= 0x00ffffff;
                    auto value = actual[pos];
                    sum += value;
                    weighted += (pos + 1) * value;
                    if (value != expected)
                    {
                        if (!mismatches)
                            std::cout << "[F-LIFE] event=mismatch rep=" << rep << " id=" << i << " word=" << j
                                << " expected=" << expected << " actual=" << value << std::endl;
                        ++mismatches;
                    }
                }
        }
    };
}

void TestTransientLifetimes(TestContext& ctx)
{
    using namespace transient_lifetimes;
    auto kind = EnvTextA("F_LIFE_KIND"), order = EnvTextA("F_LIFE_ORDER");
    bool image = kind == "image", chain = order == "chain", detail = EnvTextA("F_AUDIT_DETAIL") == "1";
    auto width = Number("F_LIFE_WIDTH"), height = Number("F_LIFE_HEIGHT"), count = Number("F_LIFE_COUNT"), baseSeed = Number("F_LIFE_SEED");
    Require((image || kind == "buffer") && (chain || order == "overlap") && width && height && count &&
        (image || height == 1) && uint64_t(baseSeed) + 3 * 53 + count < (1u << 24), "invalid lifetime input");
    auto& backend = *ctx.pGPUBackend;
    auto adapter = QueryExternalTextures(backend);
    Require(adapter.vendorId && adapter.adapterLuid, "missing lifetime adapter identity");
    std::cout << "[F-LIFE] event=case kind=" << kind << " order=" << order << " width=" << width << " height=" << height
        << " count=" << count << " seed=" << baseSeed << " reps=3 backend=" << ctx.backendName.c_str()
        << " luid=" << adapter.adapterLuid << " vendor=" << adapter.vendorId << " device=" << adapter.deviceId << " detail=" << detail << std::endl;
    auto scheduler = ctx.pThreadManager->NewScheduler();
    if (detail) gpu_memory_test::Sample(backend, "life.baseline");
    uint32_t failures = 0;
    for (uint32_t rep = 0; rep < 4; ++rep)
    {
        auto phase = "life." + std::to_string(rep);
        std::cout << "[F-LIFE] event=begin rep=" << rep << std::endl;
        auto buildStart = Now();
        Work w{backend, image, chain, detail, width, height, count, baseSeed + 53u * rep, rep};
        w.Build();
        auto buildEnd = Now();
        if (detail) gpu_memory_test::Sample(backend, phase + ".before");
        transient_scaling::Stages stages(ctx.backendName.c_str(), rep, 0);
        auto submitStart = Now();
        auto r = ExecuteGraphDeferred(backend, scheduler.get(), w.graph);
        auto submitEnd = Now();
        stages.Finish();
        if (detail) gpu_memory_test::Sample(backend, phase + ".submitted");
        w.graph.reset();
        auto waitStart = Now();
        bool ready = r.points.Empty() ? r.IsComplete() : WaitGraphPoints(backend, r.points, 60'000'000'000ull) == GPUWaitStatus::Complete;
        auto waitEnd = Now();
        bool success = ready && r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions &&
            !r.presentAttempts && r.submittedMask && r.submittedMask == r.signaledMask;
        if (detail) gpu_memory_test::Sample(backend, phase + (ready ? ".completed" : ".uncompleted"));
        auto readStart = Now();
        if (success) w.Check();
        auto readEnd = Now();
        uint32_t checked = success ? w.totalWords : 0;
        success = success && w.mismatches == 0 && w.finalToken == w.seed + 1;
        failures += !success;
        std::cout << "[F-LIFE] event=graph rep=" << rep << " seed=" << w.seed << " status=" << int(r.status)
            << " error=" << int(r.error) << " submissions=" << r.submissions << " submitted=" << r.submittedMask
            << " signaled=" << r.signaledMask << " owner=" << r.points.owner << " generation=" << r.points.generation
            << " direct=" << r.points.Value(EGPUQueueType::eDirect) << " compute=" << r.points.Value(EGPUQueueType::eCompute)
            << " copy=" << r.points.Value(EGPUQueueType::eCopy) << " present=" << r.presentAttempts << " ready=" << ready
            << " passes=" << w.passes << " draws=" << (image ? count : 0) << " dispatches=" << (image ? count : 2 * count)
            << " uploadBytes=" << (image ? 40 : 4) << " checkedWords=" << checked << " token=" << w.finalToken
            << " sum=" << w.sum << " weighted=" << w.weighted << " mismatches=" << w.mismatches << " ok=" << success
            << " buildStart=" << buildStart << " buildEnd=" << buildEnd << " buildNs=" << buildEnd - buildStart
            << " submitStart=" << submitStart << " submitEnd=" << submitEnd << " submitNs=" << submitEnd - submitStart
            << " waitStart=" << waitStart << " waitEnd=" << waitEnd << " waitNs=" << waitEnd - waitStart
            << " readStart=" << readStart << " readEnd=" << readEnd << " readNs=" << readEnd - readStart << std::endl;
    }
    if (detail) gpu_memory_test::Sample(backend, "life.final");
    std::cout << "[F-LIFE] event=end graphs=4 failures=" << failures << std::endl;
    Require(!failures, "lifetime graph failure");
}
