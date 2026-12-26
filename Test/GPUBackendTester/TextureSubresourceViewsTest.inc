namespace texture_subresource_views_test
{
    using graph_allocation_test::Require;

    static void RunSubresourceAndSwizzleChecks(TestContext& ctx)
    {
        auto scheduler = ctx.pThreadManager->NewScheduler();
        auto& b = *ctx.pGPUBackend;

        // 1. Identity swizzle sub-mip & sub-layer views on a 2DArray (8x8, 3 mips, 3 layers)
        {
            constexpr uint32_t W = 8, H = 8, Mips = 3, Layers = 3;
            auto desc = GPUTextureDescriptor::Create(W, H, ETextureFormat::E_R32_SFLOAT, ETextureType::e2DArray, Layers, Mips);
            auto tex = b.CreateGPUTexture(desc, ETextureAccessType::eSampled | ETextureAccessType::eUnorderedAccess);
            Require(bool(tex), "failed to create 2DArray texture");
            ImageHandle img(tex);

            auto seedFor = [](uint32_t mip, uint32_t layer) -> uint32_t {
                return 1000u + mip * 10000u + layer * 100000u;
            };

            // Output buffer:
            //   [0 .. 4*4*3)   : sub-mip view (baseMip=1, mipCount=1, baseLayer=0, layerCount=3, lod=0) => 48 words
            //   [48 .. 48+8*8) : sub-layer view (baseMip=0, mipCount=3, baseLayer=2, layerCount=1, lod=0) => 64 words
            //   [112 .. 112+2*2*2) : sub-mip+sub-layer view (baseMip=2, mipCount=1, baseLayer=1, layerCount=2, lod=0) => 8 words
            constexpr uint32_t subMipCount = 4 * 4 * 3;
            constexpr uint32_t subLayerCount = 8 * 8 * 1;
            constexpr uint32_t subBothCount = 2 * 2 * 2;
            constexpr uint32_t totalWords = subMipCount + subLayerCount + subBothCount;
            auto outBuf = b.CreateGPUBuffer(GPUBufferDescriptor::Create(totalWords, 4),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
            Require(bool(outBuf), "failed to create subresource output buffer");
            BufferHandle outHandle(outBuf);

            auto graph = castl::make_shared<GPUGraph>();
            for (uint32_t mip = 0; mip < Mips; ++mip)
            {
                uint32_t mw = (std::max)(1u, W >> mip);
                uint32_t mh = (std::max)(1u, H >> mip);
                for (uint32_t layer = 0; layer < Layers; ++layer)
                {
                    auto p = b.CreateShaderStruct(CANAME("ArrayWriteData"));
                    Require(p && p->Parameters(), "ArrayWriteData missing layout");
                    p->SetImage(CANAME("destination"), img, GPUTextureView::Create(mip, 1, layer, 1))
                        .SetValue(CANAME("width"), mw)
                        .SetValue(CANAME("height"), mh)
                        .SetValue(CANAME("seed"), seedFor(mip, layer));
                    graph->Comp(ComputeBatch::New(false).Dispatch(
                        {CAPATH("Shaders/Test/TestArrayWrite")}, "fillArray",
                        (mw + 3) / 4, (mh + 3) / 4, 1, {{CANAME("arrayWrite"), p}}));
                }
            }

            auto readSub = [&](uint32_t rw, uint32_t rh, uint32_t rl, uint32_t lod, uint32_t offset, GPUTextureView view) {
                auto p = b.CreateShaderStruct(CANAME("ArrayReadData"));
                Require(p && p->Parameters(), "ArrayReadData missing layout");
                p->SetImage(CANAME("source"), img, view)
                    .SetBuffer(CANAME("result"), outHandle)
                    .SetValue(CANAME("width"), rw)
                    .SetValue(CANAME("height"), rh)
                    .SetValue(CANAME("layers"), rl)
                    .SetValue(CANAME("lod"), lod)
                    .SetValue(CANAME("offset"), offset);
                graph->Comp(ComputeBatch::New(false).Dispatch(
                    {CAPATH("Shaders/Test/TestArrayRead")}, "readArray",
                    (rw + 3) / 4, (rh + 3) / 4, rl, {{CANAME("arrayRead"), p}}));
            };

            // All three use default identity swizzle with non-full subresource ranges!
            readSub(4, 4, 3, 0, 0, GPUTextureView::Create(1, 1, 0, 3));
            readSub(8, 8, 1, 0, subMipCount, GPUTextureView::Create(0, 3, 2, 1));
            readSub(2, 2, 2, 0, subMipCount + subLayerCount, GPUTextureView::Create(2, 1, 1, 2));

            auto r = ExecuteGraphDeferred(b, scheduler.get(), graph);
            Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions,
                "2DArray subresource graph failed");
            Require(WaitGraphPoints(b, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete,
                "2DArray subresource wait failed");

            std::vector<uint32_t> actual(totalWords, UINT32_MAX);
            auto rb = b.Readback(outHandle, std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size() * 4));
            Require(bool(rb), "2DArray subresource readback rejected");
            rb->Wait();
            Require(rb->IsReady(), "2DArray subresource readback incomplete");

            uint32_t idx = 0;
            // Verify sub-mip (mip=1, layers 0..2)
            for (uint32_t layer = 0; layer < 3; ++layer)
                for (uint32_t y = 0; y < 4; ++y)
                    for (uint32_t x = 0; x < 4; ++x, ++idx)
                    {
                        uint32_t exp = seedFor(1, layer) + x + 257u * y;
                        if (actual[idx] != exp)
                            throw std::runtime_error("sub-mip mismatch at idx=" + std::to_string(idx)
                                + " got=" + std::to_string(actual[idx]) + " expected=" + std::to_string(exp));
                    }
            // Verify sub-layer (mip=0, layer=2)
            for (uint32_t y = 0; y < 8; ++y)
                for (uint32_t x = 0; x < 8; ++x, ++idx)
                {
                    uint32_t exp = seedFor(0, 2) + x + 257u * y;
                    if (actual[idx] != exp)
                        throw std::runtime_error("sub-layer mismatch at idx=" + std::to_string(idx)
                            + " got=" + std::to_string(actual[idx]) + " expected=" + std::to_string(exp));
                }
            // Verify sub-mip+sub-layer (mip=2, layers 1..2)
            for (uint32_t layer = 1; layer <= 2; ++layer)
                for (uint32_t y = 0; y < 2; ++y)
                    for (uint32_t x = 0; x < 2; ++x, ++idx)
                    {
                        uint32_t exp = seedFor(2, layer) + x + 257u * y;
                        if (actual[idx] != exp)
                            throw std::runtime_error("sub-both mismatch at idx=" + std::to_string(idx)
                                + " got=" + std::to_string(actual[idx]) + " expected=" + std::to_string(exp));
                    }
            std::cout << "[subresource] array_views=PASS words=" << totalWords << std::endl;
        }

        // 2. Internal (graph-local) E_R8_UNORM texture with SingleChannel(eR) swizzle
        {
            constexpr uint32_t W = 4, H = 4;
            std::vector<uint8_t> r8Pixels(W * H);
            for (uint32_t i = 0; i < W * H; ++i) r8Pixels[i] = static_cast<uint8_t>(20u + i * 13u);

            auto outBuf = b.CreateGPUBuffer(GPUBufferDescriptor::Create(W * H, 4),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
            Require(bool(outBuf), "failed to create swizzle output buffer");
            BufferHandle outHandle(outBuf);

            auto graph = castl::make_shared<GPUGraph>();
            ImageHandle internalR8(cacore::NameHash("InternalR8Swizzle"));
            graph->AllocImage(internalR8, GPUTextureDescriptor::Create(W, H, ETextureFormat::E_R8_UNORM, ETextureType::e2D, 1, 1));
            graph->ScheduleData(internalR8, r8Pixels.data(), r8Pixels.size(), 0, true);

            auto p = b.CreateShaderStruct(CANAME("SwizzleReadData"));
            Require(p && p->Parameters(), "SwizzleReadData missing layout");
            auto swizzleView = GPUTextureView::Create(0, 1, 0, 1, ETextureAspect::eDefault,
                GPUTextureSwizzle::SingleChannel(EColorChannel::eR));
            p->SetImage(CANAME("source"), internalR8, swizzleView)
                .SetSampler(CANAME("linearSampler"), TextureSamplerDescriptor::PointClamp())
                .SetBuffer(CANAME("result"), outHandle)
                .SetValue(CANAME("width"), W)
                .SetValue(CANAME("height"), H);
            graph->Comp(ComputeBatch::New(false).Dispatch(
                {CAPATH("Shaders/Test/TestSwizzleRead")}, "sampleSwizzle",
                1, 1, 1, {{CANAME("swizzleRead"), p}}));

            auto r = ExecuteGraphDeferred(b, scheduler.get(), graph);
            Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions,
                "internal swizzle graph failed");
            Require(WaitGraphPoints(b, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete,
                "internal swizzle wait failed");

            std::vector<uint32_t> actual(W * H, 0);
            auto rb = b.Readback(outHandle, std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size() * 4));
            Require(bool(rb), "internal swizzle readback rejected");
            rb->Wait();
            Require(rb->IsReady(), "internal swizzle readback incomplete");

            for (uint32_t i = 0; i < W * H; ++i)
            {
                uint32_t v = r8Pixels[i];
                uint32_t exp = v | (v << 8) | (v << 16) | (v << 24);
                if (actual[i] != exp)
                    throw std::runtime_error("internal swizzle mismatch at px=" + std::to_string(i)
                        + " got=0x" + std::to_string(actual[i]) + " expected=0x" + std::to_string(exp));
            }
            std::cout << "[subresource] internal_swizzle=PASS pixels=" << (W * H) << std::endl;
        }

        // 3. Graph UploadImage to non-cubic 3D texture (5x3x4) -> read all 60 voxels via TestVolumeRead
        {
            constexpr uint32_t W = 5, H = 3, D = 4;
            constexpr uint32_t N = W * H * D;
            std::vector<float> voxels(N);
            for (uint32_t z = 0; z < D; ++z)
                for (uint32_t y = 0; y < H; ++y)
                    for (uint32_t x = 0; x < W; ++x)
                        voxels[(z * H + y) * W + x] = float(700u + x + 257u * y + 65537u * z);

            auto outBuf = b.CreateGPUBuffer(GPUBufferDescriptor::Create(N, 4),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
            Require(bool(outBuf), "failed to create 3D upload output buffer");
            BufferHandle outHandle(outBuf);

            auto graph = castl::make_shared<GPUGraph>();
            ImageHandle vol(cacore::NameHash("InternalVolumeUpload"));
            graph->AllocImage(vol, GPUTextureDescriptor::Create(W, H, ETextureFormat::E_R32_SFLOAT, ETextureType::e3D, D, 1));
            graph->ScheduleData(vol, voxels.data(), voxels.size() * sizeof(float), 0, true);

            auto p = b.CreateShaderStruct(CANAME("VolumeReadData"));
            Require(p && p->Parameters(), "VolumeReadData missing layout");
            p->SetImage(CANAME("source"), vol, GPUTextureView::Create(0, 1, 0, 0))
                .SetBuffer(CANAME("result"), outHandle)
                .SetValue(CANAME("width"), W)
                .SetValue(CANAME("height"), H)
                .SetValue(CANAME("depth"), D)
                .SetValue(CANAME("lod"), 0u)
                .SetValue(CANAME("offset"), 0u);
            graph->Comp(ComputeBatch::New(false).Dispatch(
                {CAPATH("Shaders/Test/TestVolumeRead")}, "readVolume",
                (W + 3) / 4, (H + 3) / 4, (D + 1) / 2, {{CANAME("volumeRead"), p}}));

            auto r = ExecuteGraphDeferred(b, scheduler.get(), graph);
            Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions,
                "3D upload graph failed");
            Require(WaitGraphPoints(b, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete,
                "3D upload wait failed");

            std::vector<uint32_t> actual(N, UINT32_MAX);
            auto rb = b.Readback(outHandle, std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size() * 4));
            Require(bool(rb), "3D upload readback rejected");
            rb->Wait();
            Require(rb->IsReady(), "3D upload readback incomplete");

            for (uint32_t i = 0; i < N; ++i)
            {
                uint32_t exp = static_cast<uint32_t>(voxels[i]);
                if (actual[i] != exp)
                    throw std::runtime_error("3D upload mismatch at voxel=" + std::to_string(i)
                        + " got=" + std::to_string(actual[i]) + " expected=" + std::to_string(exp));
            }
            std::cout << "[subresource] volume_upload=PASS voxels=" << N << std::endl;
        }

        // 4. Out-of-range baseMip / baseLayer / count rejection before submission + recovery
        {
            auto desc = GPUTextureDescriptor::Create(8, 8, ETextureFormat::E_R32_SFLOAT, ETextureType::e2DArray, 2, 2);
            auto outBuf = b.CreateGPUBuffer(GPUBufferDescriptor::Create(64, 4),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
            BufferHandle outHandle(outBuf);

            GPUTextureView const badViews[] = {
                GPUTextureView::Create(2, 1, 0, 1), // baseMip out of range
                GPUTextureView::Create(1, 2, 0, 1), // baseMip + mipCount > mipLevels
                GPUTextureView::Create(0, 1, 2, 1), // baseLayer out of range
                GPUTextureView::Create(0, 1, 1, 2), // baseLayer + layerCount > layers
            };
            for (size_t k = 0; k < std::size(badViews); ++k)
            {
                auto graph = castl::make_shared<GPUGraph>();
                ImageHandle arr(cacore::NameHash("InternalBadArray"));
                graph->AllocImage(arr, desc);
                auto p = b.CreateShaderStruct(CANAME("ArrayReadData"));
                p->SetImage(CANAME("source"), arr, badViews[k])
                    .SetBuffer(CANAME("result"), outHandle)
                    .SetValue(CANAME("width"), 8u).SetValue(CANAME("height"), 8u)
                    .SetValue(CANAME("layers"), 1u).SetValue(CANAME("lod"), 0u).SetValue(CANAME("offset"), 0u);
                graph->Comp(ComputeBatch::New(false).Dispatch(
                    {CAPATH("Shaders/Test/TestArrayRead")}, "readArray",
                    2, 2, 1, {{CANAME("arrayRead"), p}}));
                auto r = ExecuteGraphDeferred(b, scheduler.get(), graph);
                Require(r.status == GraphStatus::Rejected && r.error == GraphError::Validation && !r.submissions,
                    "out-of-range subresource view was not rejected");
            }
            std::cout << "[subresource] oob_rejection=PASS count=4" << std::endl;
        }

        // 5. Internal (graph-local) 2DArray subresource write+read + external OOB view + invalid e2D layers>1 rejection
        {
            // 5a. Graph-local 2DArray sub-mip + sub-layer view
            constexpr uint32_t W = 4, H = 4, Mips = 2, Layers = 2;
            constexpr uint32_t subWords = 2 * 2 * 1;
            auto outBuf = b.CreateGPUBuffer(GPUBufferDescriptor::Create(subWords, 4),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
            Require(bool(outBuf), "failed to create internal 2DArray output buffer");
            BufferHandle outHandle(outBuf);

            auto graph = castl::make_shared<GPUGraph>();
            ImageHandle arr(cacore::NameHash("InternalSubresourceArray"));
            graph->AllocImage(arr, GPUTextureDescriptor::Create(W, H, ETextureFormat::E_R32_SFLOAT, ETextureType::e2DArray, Layers, Mips));
            for (uint32_t mip = 0; mip < Mips; ++mip)
            {
                uint32_t mw = (std::max)(1u, W >> mip);
                uint32_t mh = (std::max)(1u, H >> mip);
                for (uint32_t layer = 0; layer < Layers; ++layer)
                {
                    auto p = b.CreateShaderStruct(CANAME("ArrayWriteData"));
                    p->SetImage(CANAME("destination"), arr, GPUTextureView::Create(mip, 1, layer, 1))
                        .SetValue(CANAME("width"), mw).SetValue(CANAME("height"), mh)
                        .SetValue(CANAME("seed"), 5000u + mip * 1000u + layer * 10000u);
                    graph->Comp(ComputeBatch::New(false).Dispatch(
                        {CAPATH("Shaders/Test/TestArrayWrite")}, "fillArray", 1, 1, 1, {{CANAME("arrayWrite"), p}}));
                }
            }
            auto readP = b.CreateShaderStruct(CANAME("ArrayReadData"));
            readP->SetImage(CANAME("source"), arr, GPUTextureView::Create(1, 1, 1, 1))
                .SetBuffer(CANAME("result"), outHandle)
                .SetValue(CANAME("width"), 2u).SetValue(CANAME("height"), 2u)
                .SetValue(CANAME("layers"), 1u).SetValue(CANAME("lod"), 0u).SetValue(CANAME("offset"), 0u);
            graph->Comp(ComputeBatch::New(false).Dispatch(
                {CAPATH("Shaders/Test/TestArrayRead")}, "readArray", 1, 1, 1, {{CANAME("arrayRead"), readP}}));
            auto r = ExecuteGraphDeferred(b, scheduler.get(), graph);
            Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions,
                "internal 2DArray subresource graph failed");
            Require(WaitGraphPoints(b, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete,
                "internal 2DArray wait failed");
            std::vector<uint32_t> actual(subWords, UINT32_MAX);
            auto rb = b.Readback(outHandle, std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size() * 4));
            Require(bool(rb), "internal 2DArray readback rejected");
            rb->Wait();
            Require(rb->IsReady(), "internal 2DArray readback incomplete");
            for (uint32_t y = 0, idx = 0; y < 2; ++y)
                for (uint32_t x = 0; x < 2; ++x, ++idx)
                {
                    uint32_t exp = 16000u + x + 257u * y;
                    if (actual[idx] != exp)
                        throw std::runtime_error("internal 2DArray mismatch at idx=" + std::to_string(idx)
                            + " got=" + std::to_string(actual[idx]) + " expected=" + std::to_string(exp));
                }

            // 5b. External 2DArray immediate OOB view rejection
            auto extArr = b.CreateGPUTexture(
                GPUTextureDescriptor::Create(4, 4, ETextureFormat::E_R32_SFLOAT, ETextureType::e2DArray, 2, 2),
                ETextureAccessType::eSampled);
            Require(bool(extArr), "failed to create external 2DArray for OOB check");
            bool rejectedExt = false;
            try
            {
                auto badP = b.CreateShaderStruct(CANAME("ArrayReadData"));
                badP->SetImage(CANAME("source"), ImageHandle(extArr), GPUTextureView::Create(0, 1, 2, 1));
            }
            catch (std::invalid_argument const&)
            {
                rejectedExt = true;
            }
            Require(rejectedExt, "external 2DArray OOB view was not immediately rejected");

            // 5c. Invalid e2D descriptor with layers > 1 rejected on both external creation and graph allocation
            auto invalidDesc = GPUTextureDescriptor::Create(4, 4, ETextureFormat::E_R32_SFLOAT, ETextureType::e2D, 3, 1);
            bool rejectedCreate = false;
            try
            {
                auto badTex = b.CreateGPUTexture(invalidDesc, ETextureAccessType::eSampled);
                rejectedCreate = !bool(badTex);
            }
            catch (std::invalid_argument const&)
            {
                rejectedCreate = true;
            }
            Require(rejectedCreate, "e2D texture with layers > 1 was not rejected");

            auto badGraph = castl::make_shared<GPUGraph>();
            ImageHandle badInternal(cacore::NameHash("InvalidE2DLayers"));
            badGraph->AllocImage(badInternal, invalidDesc);
            auto badReadP = b.CreateShaderStruct(CANAME("ArrayReadData"));
            badReadP->SetImage(CANAME("source"), badInternal, GPUTextureView::Create(0, 1, 0, 1))
                .SetBuffer(CANAME("result"), outHandle)
                .SetValue(CANAME("width"), 4u).SetValue(CANAME("height"), 4u)
                .SetValue(CANAME("layers"), 1u).SetValue(CANAME("lod"), 0u).SetValue(CANAME("offset"), 0u);
            badGraph->Comp(ComputeBatch::New(false).Dispatch(
                {CAPATH("Shaders/Test/TestArrayRead")}, "readArray", 1, 1, 1, {{CANAME("arrayRead"), badReadP}}));
            auto badR = ExecuteGraphDeferred(b, scheduler.get(), badGraph);
            Require(badR.status == GraphStatus::Rejected && badR.error == GraphError::Validation && !badR.submissions,
                "graph-local e2D texture with layers > 1 was not rejected before submission");

            // Confirm backend remains healthy after rejected graph
            auto recoverGraph = castl::make_shared<GPUGraph>();
            ImageHandle okImg(cacore::NameHash("RecoverAfterInvalidDesc"));
            recoverGraph->AllocImage(okImg, GPUTextureDescriptor::Create(4, 4, ETextureFormat::E_R8G8B8A8_UNORM));
            recoverGraph->Rast(RenderPass::New(okImg, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1))));
            auto recoverR = ExecuteGraphDeferred(b, scheduler.get(), recoverGraph);
            Require(recoverR.status == GraphStatus::Success && recoverR.error == GraphError::None && recoverR.submissions,
                "backend failed to recover after rejected descriptor graph");
            Require(WaitGraphPoints(b, recoverR.points, 10'000'000'000ull) == GPUWaitStatus::Complete,
                "recovery graph wait failed");

            std::cout << "[subresource] extra_guards=PASS internal_array=4 ext_oob=1 invalid_2d_layers=1" << std::endl;
        }
    }
}

void TestTextureSubresourceViews(TestContext& ctx)
{
    texture_subresource_views_test::RunSubresourceAndSwizzleChecks(ctx);
}
