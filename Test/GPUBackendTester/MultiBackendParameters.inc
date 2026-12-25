// Each invocation owns both backends. --backend determines the first one,
// which survives the other backend's hot reload and release.
namespace multi_parameters
{
    namespace fs = std::filesystem;
    using nested_draw::Pixel;
    using shader_version_tests::Artifact;
    using Probe = Tester::Drawing::Probe;
    using Graph = castl::shared_ptr<GPUGraph>;
    constexpr char library[] = "Shared";
    constexpr char path[] = "Shaders/Test/Probe.slang";

    void Check(bool condition, std::string const& message)
    {
        if (!condition) throw std::runtime_error("Dual backend parameters: " + message);
    }

    void Sources(TestContext& ctx, fs::path const& root)
    {
        std::ifstream input(fs::path(ctx.resourcePath).parent_path() / "Test/ShaderParameters/Typed" / path);
        std::string source((std::istreambuf_iterator<char>(input)), {});
        for (auto version : {"A", "B"})
        {
            auto file = root / version / "src" / path;
            fs::create_directories(file.parent_path());
            if (*version == 'B')
            {
                constexpr std::string_view old = "v.pair.weight, 1)";
                auto pos = source.find(old);
                Check(pos != source.npos, "unexpected Probe source");
                source.replace(pos, old.size(), "v.pair.weight, 0)");
            }
            std::ofstream output(file);
            output.exceptions(std::ios::failbit | std::ios::badbit);
            output << source;
            output.close();
        }
    }

    struct Side
    {
        bool vk;
        CRenderBackend& backend;
        IShaderLibraryMounts& mounts;
        TaskScheduler* scheduler;
        char const* name;
        uint8_t marker;
        Artifact a{}, b{};
        ShaderLibraryVersion old, current;

        enum class Fixture { Reload, Cached };
        Side(TestContext& ctx, bool vulkan, TaskScheduler* tasks, fs::path const& root, Fixture fixture = Fixture::Reload)
            : vk(vulkan), backend(*ShaderObjectBackend(ctx, vk)), mounts(dynamic_cast<IShaderLibraryMounts&>(backend)),
              scheduler(tasks), name(vk ? "RenderBackend_Vulkan" : "RenderBackend_D3D12"), marker(vk ? 193 : 223)
        {
            if (fixture == Fixture::Cached)
            {
                a.file = root / (vk ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
                CheckShaderLibraryVersion(a.file, "shLib-v4");
                a.digest = HashFileHex(a.file);
                Check(a.digest.size() == 64, "missing digest for " + a.file.string());
            }
            else
            {
                auto module = GetModuleHandleW(vk ? L"VulkanRenderBackend.dll" : L"D3D12RenderBackend.dll");
                auto* compiler = ctx.pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
                Check(module && compiler, "missing compiler or backend");
                a = shader_version_tests::Compile(module, compiler, root, vk, false);
                b = shader_version_tests::Compile(module, compiler, root, vk, true);
                Check(a.digest != b.digest, "identical reload fixtures");
            }
            auto mounted = mounts.MountShaderLibrary(library, a.file, ShaderManifestPath(a.file));
            Check(mounted && mounted.digest == a.digest, "mount " + a.file.string() + " " + mounted.error);
            old = current = mounts.AcquireShaderLibrary(library);
            Verify();
            if (fixture == Fixture::Cached)
                CA_LOG("[dual] mounted {} file={} digest={}", name, a.file.string(), mounted.digest);
        }

        void Verify() const
        {
            auto actual = mounts.AcquireShaderLibrary(library);
            Check(actual && actual == current && mounts.OwnsShaderLibrary(actual) &&
                actual->digest == (current == old ? a : b).digest, "version changed on " + std::string(name));
        }

        void Replace(bool stale)
        {
            auto const& file = stale ? a.file : b.file;
            auto result = mounts.ReplaceShaderLibrary(library, old, file, ShaderManifestPath(file));
            if (stale)
            {
                // Request a different payload with the expired expectation.
                Check(!result && result.error.find(shader_version_tests::stale) != std::string::npos,
                    "stale update was not refused: " + result.error);
                CA_LOG("[dual] refused {}", result.error);
            }
            else
            {
                Check(result && result.digest == b.digest, "replace " + result.error);
                current = mounts.AcquireShaderLibrary(library);
                Check(current && current != old && current->id != old->id, "generation did not advance");
            }
            Verify();
        }

        auto Texture() const
        {
            return backend.CreateGPUTexture(GPUTextureDescriptor::Create(1, 1, ETextureFormat::E_R8G8B8A8_UNORM),
                ETextureAccessType::eSampled | ETextureAccessType::eTransferDst);
        }
    };

    struct Frame
    {
        Graph graph;
        ImageHandle target;
        uint64_t stride;
    };

    Frame Record(Side const& side, Side const* foreign = nullptr)
    {
        auto& device = side.backend;
        auto graph = device.CreateRecordingGraph();
        auto objects = Probe::CreateObjects(device, library, 2);
        auto block = Probe::Create(device, library);
        std::array<Tester::ProbeData, 2> records{};
        auto fill = [](Tester::ProbeData& v, float x, float y, float weight, float u, float w, float z, float k) {
            v.axes = { k/255, (k+1)/255, x/255, y/255, (k+2)/255, (k+3)/255 };
            v.pair = Tester::SamplePair::Create({u/255, w/255}, weight/255);
            v.tint = {0, 0, z/255, 1};
        };
        fill(records[0], 17, 29, 41, 53, 67, 79, 1);
        fill(records[1], 97, 109, 127, 139, 151, 163, 5);
        auto texture = side.Texture();
        block.objects = objects;
        block.linearSampler = TextureSamplerDescriptor::Create(ETextureSamplerFilterMode::eNearest, nested_draw::clamp);
        block.albedo = texture;
        if (foreign)
        {
            auto other = foreign->Texture();
            Check(bool(other), "missing foreign texture");
            shader_object_tests::Reject([&] { block.albedo = other; }, {"owner"});
            CA_LOG("[dual] C++ {} rejected foreign albedo owner before submission", side.name);
            block.albedo = texture;
        }
        graph->ScheduleData(objects, records);
        graph->ScheduleData(ImageHandle(texture), Pixel{side.marker, 0, 0, 255});
        ImageHandle target(device.CreateGPUTexture(GPUTextureDescriptor::Create(4, 1, ETextureFormat::E_R8G8B8A8_UNORM),
            ETextureAccessType::eRT | ETextureAccessType::eTransferSrc));
        graph->Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 1, 0)))
            .SetShaderInfo(ShaderInfo{"Shared::Shaders/Test/Probe"}).SetParam(CANAME("probe"), block)
            .Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
        return {graph, target, objects.Stride()};
    }

    // The host borrows only from the managed fixture's live graph leases.
    // It waits for every submission before the next Tick may release a lease.
    Frame Borrow(HostProbeReadings const& values, bool first)
    {
        auto* graph = reinterpret_cast<GPUGraph*>(values.U64(first ? "firstGraph" : "secondGraph"));
        auto* image = reinterpret_cast<GPUTexture*>(values.U64(first ? "firstTarget" : "secondTarget"));
        Check(graph && image, "missing retained managed graph or image");
        return {Graph(graph, [](GPUGraph*) {}), ImageHandle(castl::shared_ptr<GPUTexture>(image, [](GPUTexture*) {})),
            values.U64(first ? "firstStride" : "secondStride")};
    }

    void Read(Side const& side, Frame const& frame, bool updated, char const* language, char const* phase)
    {
        side.Verify();
        auto const& graph = *frame.graph;
        auto const& pass = graph.GetRenderPasses().at(0);
        auto const& block = pass.FrozenParameters().at("probe");
        auto expectedVersion = updated ? side.current : side.old;
        Check(block && block->Version() == expectedVersion && block->IsFrozen() &&
            pass.GetDrawCallBatches().at(0).RecordedProgram() == expectedVersion, "wrong recorded version");
        auto const& [handle, data] = graph.GetDataTransfers().at(0).m_BufferDataUploads.at(0);
        auto buffer = handle.GetExternalManagedBuffer();
        auto stride = side.vk ? 160u : 140u;
        auto axes = side.vk ? 112u : 104u;
        auto pair = side.vk ? 144u : 128u;
        Check(buffer && buffer->GetDescriptor().stride == stride && buffer->ShaderStride() == stride &&
            frame.stride == stride && buffer->GetDescriptor().count == 2 &&
            block->Parameters()->Field("objects").Buffer().GetExternalManagedBuffer() == buffer &&
            data.storage && data.dataSize == 2*stride && !data.dstOffset, "wrong buffer or stride");
        std::array<Pixel, 4> expected{
            Pixel{17,29,41,255}, Pixel{53,67,79,side.marker}, Pixel{97,109,127,255}, Pixel{139,151,163,side.marker}};
        if (updated) expected[0][3] = expected[2][3] = 0;
        for (unsigned i : {0u, 1u})
        {
            auto field = [&](size_t at, uint8_t value) {
                float f;
                std::memcpy(&f, data.storage.get() + stride*i + at, sizeof f);
                Check(std::abs(f - value/255.f) < 1.e-6f, "wrong field at " + std::to_string(stride*i + at));
            };
            field(axes+8, expected[2*i][0]);
            field(axes+(side.vk ? 16 : 12), expected[2*i][1]);
            field(pair, expected[2*i+1][0]);
            field(pair+4, expected[2*i+1][1]);
            field(pair+8, expected[2*i][2]);
        }
        auto result = ExecuteGraphDeferred(side.backend, side.scheduler, frame.graph);
        Check(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
            result.points.Value(EGPUQueueType::eDirect) &&
            WaitGraphPoints(side.backend, result.points, shader_version_tests::timeoutNs) == GPUWaitStatus::Complete,
            "graph execution failed");
        std::array<Pixel, 4> actual{};
        std::array<uint8_t, 16> bytes{};
        auto ticket = side.backend.Readback(frame.target, bytes);
        Check(bool(ticket), "image readback failed");
        ticket->Wait();
        std::memcpy(actual.data(), bytes.data(), bytes.size());
        CA_LOG("[dual] pid={} {} {} {} owner={} graph={} Shared id={} digest={} stride={} axes={} pair={} direct={}",
            GetCurrentProcessId(), language, phase, side.name, static_cast<void*>(&side.backend),
            static_cast<void*>(frame.graph.get()), expectedVersion->id, expectedVersion->digest,
            buffer->ShaderStride(), axes, pair, result.points.Value(EGPUQueueType::eDirect));
        for (size_t x = 0; x < actual.size(); ++x)
            CA_LOG("[dual] x={} expected={} actual={}", x, nested_draw::Color(expected[x]), nested_draw::Color(actual[x]));
        Check(actual == expected, "pixel mismatch");
    }

    HostProbeReadings Tick(cs_script::IScriptHost& host, char const* phase)
    {
        SetEnvironmentVariableA("CASCADED_DUAL_PHASE", phase);
        auto rc = host.Tick(.016);
        HostProbeReadings values;
        auto probe = std::string("dual-") + phase;
        Check(rc > 0 && ReadHostProbeReadings("test_output/TestMultiBackendParameters.log", probe.c_str(), &values),
            probe + " missing readings: " + host.LastError());
        return values;
    }

    // Use the receiving backend's own graph, with no shader to mask a
    // missing resource check. Only the owner of the destination differs.
    void RawHandles(Side const& owner, Side const& other, Frame const& frame, fs::path const& legacy)
    {
        auto const& [typed, data] = frame.graph->GetDataTransfers().at(0).m_BufferDataUploads.at(0);
        auto plain = [](Side const& side) {
            return side.backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, 64),
                EBufferUsage::eStructuredBuffer | EBufferUsage::eDataSrc | EBufferUsage::eDataDst);
        };
        auto buffer = plain(owner);
        auto foreign = plain(other);
        auto texture = owner.backend.CreateGPUTexture(GPUTextureDescriptor::Create(1, 1, ETextureFormat::E_R8G8B8A8_UNORM),
            ETextureAccessType::eRT | ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst |
            ETextureAccessType::eSampled);
        Check(buffer && foreign && !buffer->ShaderStride() && !foreign->ShaderStride() && texture,
            "invalid raw handle controls");
        BufferHandle raw(buffer);
        ImageHandle image(texture);
        auto verify = [&](char const* label, auto record) {
            for (auto* side : {&owner, &other})
            {
                auto graph = side->backend.CreateRecordingGraph();
                record(*graph);
                auto result = ExecuteGraphDeferred(side->backend, side->scheduler, graph);
                if (side == &owner)
                    Check(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
                        !result.points.Empty() && WaitGraphPoints(side->backend, result.points,
                        shader_version_tests::timeoutNs) == GPUWaitStatus::Complete, std::string("local ") + label);
                else
                    Check(result.status == GraphStatus::Rejected && result.error == GraphError::Validation &&
                        !result.submissions && !result.submittedMask && !result.signaledMask && !result.completedMask &&
                        result.points.Empty(), std::string("foreign ") + label);
            }
            CA_LOG("[dual] {} raw {} local=complete foreign=validation submissions=0", owner.name, label);
        };
        auto read = [&](auto const& handle, auto const& expected) {
            auto actual = expected;
            actual.fill(0);
            auto token = owner.backend.Readback(handle, actual);
            Check(bool(token), "local raw readback");
            token->Wait();
            Check(actual == expected, "raw readback bytes");
            actual.fill(0);
            Check(!other.backend.Readback(handle, actual), "foreign readback accepted");
        };
        for (bool copy : {true, false})
        {
            std::array<uint8_t, 64> bytes{};
            bytes.fill(copy ? 37 : 91);
            Pixel pixel{bytes.front(), owner.marker, 11, 255};
            verify(copy ? "typed-copy" : "typed-borrow", [&](GPUGraph& g) {
                g.ScheduleData(typed, data.storage.get(), data.dataSize, 0, copy);
            });
            verify(copy ? "buffer-copy" : "buffer-borrow", [&](GPUGraph& g) {
                g.ScheduleData(raw, bytes.data(), bytes.size(), 0, copy);
            });
            read(raw, bytes);
            verify(copy ? "image-copy" : "image-borrow", [&](GPUGraph& g) {
                g.ScheduleData(image, pixel.data(), pixel.size(), 0, copy);
            });
            read(image, pixel);
        }
        verify("attachment", [&](GPUGraph& g) {
            g.Rast(RenderPass::New(image, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 0, 1))));
        });
        verify("finalize", [&](GPUGraph& g) { g.Finalize(image, ETextureAccessType::eSampled); });
        read(image, Pixel{255, 0, 0, 255});

        auto file = legacy / (owner.vk ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
        auto mounted = owner.mounts.MountShaderLibrary("LegacyMesh", file, ShaderManifestPath(file));
        Check(bool(mounted), "mount v2mesh " + mounted.error);
        auto block = owner.backend.CreateShaderStruct("LegacyMesh::SceneParameters");
        Check(block && !block->Parameters(), "expected historical block without layout");
        block->SetBuffer(CANAME("camera"), raw);
        shader_object_tests::Reject([&] { block->SetBuffer(CANAME("camera"), BufferHandle(foreign)); }, {"owner"});
        CA_LOG("[dual] {} raw readbacks=matched foreign=null v2mesh camera local=ok foreign=rejected", owner.name);
    }

    void CheckPreview(Side const& side, ShaderLibraryVersion const& candidate, Frame const& recorded)
    {
        auto layout = side.mounts.ResolveShaderLayout(library, "ProbeParameters", path);
        auto block = side.backend.CreateShaderStruct("Shared::ProbeParameters");
        Check(layout && layout.generation == candidate && side.mounts.IsCurrent(layout) &&
            block && block->Version() == candidate && !candidate->Current() && side.old->Current(),
            "candidate layout lookup escaped the preview boundary");
        shader_object_tests::Reject([&] { recorded.graph->UseShaderLibrary(candidate); }, {"unpublished"});
        shader_object_tests::Reject([&] { DrawCallBatch::New().SetParam(CANAME("probe"), block); }, {"unpublished"});
        GPUGraph legacy;
        Check(legacy.ResolveShaderVersion(side.mounts, library, DrawCallBatch::New()) == side.old &&
            side.mounts.RecordingContext().lock()->Find(library) == side.old &&
            recorded.graph->GetRenderPasses().at(0).GetDrawCallBatches().at(0).RecordedProgram() == side.old,
            "candidate selected for an existing graph");
        CA_LOG("[dual-batch] {} preview={} recording={}", side.name, candidate->id, side.old->id);
    }

    void BatchExercise(Side& first, Side& second)
    {
        using Batch = ShaderLibraryBatch;
        auto add = [](Batch& batch, Side const& side, Artifact const& artifact) {
            return batch.Add(side.mounts, library, side.current, artifact.file, ShaderManifestPath(artifact.file));
        };
        auto reject = [](auto action, char const* reason) {
            try { action(); }
            catch (std::runtime_error const& error)
            {
                Check(std::string_view(error.what()).find(reason) != std::string_view::npos, error.what());
                CA_LOG("[dual-batch] refused {}", error.what());
                return;
            }
            throw std::runtime_error(std::string("Accepted invalid batch: ") + reason);
        };
        constexpr char control[] = "BatchControl";
        Batch initial;
        for (auto* side : {&first, &second})
            initial.Add(side->mounts, control, {}, side->a.file, ShaderManifestPath(side->a.file));
        initial.Lock();
        initial.Commit();
        auto snapshot = [&] {
            return Batch::Snapshot({{first.mounts, library}, {second.mounts, library},
                {first.mounts, control}, {second.mounts, control}});
        };
        auto before = snapshot();
        Check(before[0] == first.old && before[1] == second.old && before[2] && before[3] &&
            before[2]->digest == first.a.digest && before[3]->digest == second.a.digest, "initial group");
        {
            Batch invalid;
            std::weak_ptr<ShaderLibraryGeneration const> discarded = add(invalid, first, first.b);
            reject([&] { add(invalid, second, first.b); }, "Manifest targets ");
            Check(discarded.expired() && snapshot() == before, "second prepare failure published a partial group");
            CA_LOG("[dual-batch] second={} prepare-failed unchanged", second.name);
        }
        {
            Batch stale, dependency;
            add(stale, first, first.b);
            add(stale, second, second.b);
            dependency.Expect(second.mounts, library, second.current);
            dependency.Enter();
            // The competing writer deliberately keeps the same digest. The
            // expected generation must still fail and the winner must survive.
            ShaderMountResult result;
            ShaderLibraryVersion winner;
            std::jthread writer([&] {
                auto const& file = second.a.file;
                result = second.mounts.ReplaceShaderLibrary(library, second.current, file, ShaderManifestPath(file));
                winner = second.mounts.AcquireShaderLibrary(library);
            });
            writer.join();
            Check(result && result.digest == second.a.digest && winner && winner != second.current,
                "competing replacement failed " + result.error);
            Check(second.mounts.AcquireShaderLibrary(library) == second.current,
                "competing replacement changed the pinned initialization dependency");
            reject([&] { stale.Lock(); }, shader_version_tests::stale);
            reject([&] { dependency.Lock(); }, shader_version_tests::stale);
            before[1] = second.old = second.current = winner;
            Check(snapshot() == before, "failed batch changed an owner or reverted the winner");
            first.Verify();
            second.Verify();
            CA_LOG("[dual-batch] second={} stale winner={}", second.name, winner->id);
        }
        {
            Batch abandoned;
            add(abandoned, first, first.b);
            add(abandoned, second, second.b);
            abandoned.Enter();
            abandoned.Lock();
        }
        Check(snapshot() == before, "abandoned locked batch published");
        auto oldFirst = Record(first);
        auto oldSecond = Record(second);
        Read(first, oldFirst, false, "C++", "batch-A");
        Read(second, oldSecond, false, "C++", "batch-A");

        Batch batch;
        auto after = before;
        after[0] = add(batch, first, first.b);
        after[1] = add(batch, second, second.b);
        batch.Enter();
        CheckPreview(first, after[0], oldFirst);
        CheckPreview(second, after[1], oldSecond);
        Check(snapshot() == before, "preview leaked to committed group");
        std::atomic<bool> ready{false}, committed{false};
        std::exception_ptr failure;
        size_t oldReads = 0, newReads = 0;
        std::jthread reader([&](std::stop_token stop) {
            try
            {
                for (auto* side : {&first, &second})
                {
                    side->Verify();
                    Check(side->mounts.ResolveShaderLayout(library, "ProbeParameters", path).generation == side->old,
                        "preview leaked to another thread");
                }
                while (!stop.stop_requested())
                {
                    bool mustSeeNew = committed.load();
                    auto versions = snapshot();
                    if (versions == before && !mustSeeNew) ++oldReads;
                    else if (versions == after) ++newReads;
                    else throw std::runtime_error("mixed group, regression or unrelated library changed");
                    ready = true;
                    if (mustSeeNew) return;
                    std::this_thread::yield();
                }
            }
            catch (...) { failure = std::current_exception(); ready = true; }
        });
        while (!ready) std::this_thread::yield();
        batch.Lock();
        batch.Commit();
        committed = true;
        reader.join();
        if (failure) std::rethrow_exception(failure);
        Check(oldReads && newReads && snapshot() == after, "missing coherent publication observations");
        CA_LOG("[dual-batch] committed oldReads={} newReads={} controls=unchanged", oldReads, newReads);
        first.current = after[0];
        second.current = after[1];
        Read(first, Record(first), true, "C++", "batch-B");
        Read(second, Record(second), true, "C++", "batch-B");
        Read(first, oldFirst, false, "C++", "batch-replay-A");
        Read(second, oldSecond, false, "C++", "batch-replay-A");

        // Restore A through a reverse-order publication for the independent
        // native/managed single-owner exercise below.
        Batch restore;
        auto nextSecond = add(restore, second, second.a);
        auto nextFirst = add(restore, first, first.a);
        restore.Lock();
        restore.Commit();
        before[0] = first.old = first.current = nextFirst;
        before[1] = second.old = second.current = nextSecond;
        Check(snapshot() == before, "reverse-order publication");
    }

    void Exercise(Side const& first, Side& second, cs_script::IScriptHost& host, fs::path const& legacy)
    {
        auto a = Record(first, &second);
        auto b = Record(second, &first);
        auto warm = Tick(host, "warm");
        auto ma = Borrow(warm, true);
        auto mb = Borrow(warm, false);
        auto control = [&] (char const* phase) {
            Read(first, a, false, "C++", phase);
            Read(first, ma, false, "C#", phase);
        };
        auto replay = [&](char const* phase) {
            Read(second, b, false, "C++", phase);
            Read(second, mb, false, "C#", phase);
        };
        control("warm");
        replay("warm");
        RawHandles(first, second, a, legacy);
        RawHandles(second, first, b, legacy);
        second.Replace(false);
        auto next = Record(second);
        auto managed = Borrow(Tick(host, "new"), false);
        replay("old-A");
        control("after-update");
        Read(second, next, true, "C++", "new-B");
        Read(second, managed, true, "C#", "new-B");
        replay("replay-A");
        second.Replace(true);
        control("after-failure");
        Read(second, Record(second), true, "C++", "retry-B");
        Read(second, Borrow(Tick(host, "retry"), false), true, "C#", "retry-B");
    }
}

static void TestCachedShaderLibraries(TestContext& ctx)
{
    using namespace multi_parameters;
    fs::path assets = EnvTextA("CASCADED_CACHED_SHADER_ASSETS");
    Check(fs::is_directory(assets), "CASCADED_CACHED_SHADER_ASSETS must point to existing CAAssets");
    auto* vk = ShaderObjectBackend(ctx, true);
    auto* dx = ShaderObjectBackend(ctx, false);
    Check(vk && dx && vk != dx, "missing named backends");
    Check(!ctx.pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>(), "unexpected compiler");
    auto scheduler = ctx.pThreadManager->NewScheduler();
    bool firstVk = ctx.backendName == "vulkan";
    Side first(ctx, firstVk, scheduler.get(), assets, Side::Fixture::Cached);
    Side second(ctx, !firstVk, scheduler.get(), assets, Side::Fixture::Cached);
    Read(first, Record(first), false, "C++", "cached");
    Read(second, Record(second), false, "C++", "cached");
}

static void TestMultiBackendParameters(TestContext& ctx)
{
    using namespace multi_parameters;
    auto* modules = ctx.pModuleManager;
    auto* host = modules->GetInstance<cs_script::IScriptHost>();
    Check(host && host->IsAvailable(), "missing script host");
    auto* vk = ShaderObjectBackend(ctx, true);
    auto* dx = ShaderObjectBackend(ctx, false);
    Check(vk && dx && vk != dx, "missing named backends");
    bool firstVk = ctx.backendName == "vulkan";
    SetEnvironmentVariableA("CASCADED_DUAL_FIRST", ctx.backendName.c_str());
    auto root = cacore::CascadedTemp::Root() / ("dual-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    Sources(ctx, root);
    auto scheduler = ctx.pThreadManager->NewScheduler();
    Side first(ctx, firstVk, scheduler.get(), root);
    Side second(ctx, !firstVk, scheduler.get(), root);
    constexpr auto id = kBindingInterfaceIdgraphics_backend__CRenderBackend;
    auto* provider = modules->GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"));
    Check(provider && host->GetInterfaceInstance(id, first.name) == &first.backend &&
        host->GetInterfaceInstance(id, second.name) == &second.backend, "incorrect named registration");
    // Deliberately warm the retiring alias. No consumer may retain it.
    host->SetInterfaceInstance(id, nullptr, &second.backend);
    BatchExercise(first, second);
    Exercise(first, second, *host, fs::path(ctx.resourcePath).parent_path() / "Test/ShaderParameters/Legacy/v2mesh/assets");
    Tick(*host, "drop");
    second.old.reset();
    second.current.reset();
    host->SetInterfaceInstance(id, second.name, nullptr);
    modules->RemoveInstance<CRenderBackend>(second.name);
    Check(Tick(*host, "invalidate").U64("oldDisposed") == 1, "managed default was not invalidated");
    second.backend.Release();
    auto* current = host->GetInterfaceInstance(id, nullptr);
    Check(!ShaderObjectBackend(ctx, second.vk) && !host->GetInterfaceInstance(id, second.name) &&
        (!current || current == &first.backend) && ShaderObjectBackend(ctx, first.vk) == &first.backend &&
        host->GetInterfaceInstance(id, first.name) == &first.backend &&
        modules->GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike")) == provider,
        "incorrect registry after release");
    CA_LOG("[dual] released {} named=null retiredDefault=cleared surviving={}", second.name, first.name);
    Read(first, Record(first), false, "C++", "survive");
    Read(first, Borrow(Tick(*host, "survive"), true), false, "C#", "survive");
    Tick(*host, "done");
    SetEnvironmentVariableA("CASCADED_DUAL_PHASE", nullptr);
    SetEnvironmentVariableA("CASCADED_DUAL_FIRST", nullptr);
}
