static void TestShaderImageDependency(TestContext& ctx)
{
    auto require = DeferredGraphTest::Require;
    auto& backend = *ctx.pGPUBackend;
    auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(4, 1, ETextureFormat::E_R32G32B32A32_SFLOAT),
        ETextureAccessType::eSampled | ETextureAccessType::eUnorderedAccess);
    auto write = backend.CreateShaderStruct(CANAME("S8WriteRoot"));
    auto read = backend.CreateShaderStruct(CANAME("S8ReadRoot"));
    require(texture && write && read, "missing image dependency resources");
    ImageHandle shared(texture);
    auto view = GPUTextureView::Create(0,1,0,1);
    write->Parameters()->Field("outputTex").SetImage(shared, view);
    read->Parameters()->Field("tex").SetImage(shared, view);
    read->Parameters()->Field("samp").SetSampler(TextureSamplerDescriptor::PointClamp());
    for (auto const& block : {write, read})
    {
        auto* params = block->Parameters();
        auto plan = ResolveShaderBindings(*params->Layout().layout, [&](std::string const& name) {
            return name == "scene" ? params : nullptr;
        });
        auto item = std::find_if(plan.begin(), plan.end(), [](auto const& r) { return r.kind == ShaderBindingKind::Image; });
        require(item != plan.end() && item->count == 1 && item->writable == (block == write) &&
            item->elements[0].image.GetExternalManagedTexture() == texture, "incorrect shader access");
        CA_LOG("[S8 dependency] {} writable={} space={} slot={}", item->path, item->writable, item->space, item->slot);
    }
    auto producer = castl::make_shared<GPUGraph>();
    ShaderStructDic blocks;
    blocks[CANAME("scene")] = write;
    auto batch = ComputeBatch::New(true);
    batch.Dispatch({CAPATH("Shaders/Test/S8Write")}, "writeKernel", 4, 1, 1, blocks);
    producer->Comp(batch);
    auto consumer = castl::make_shared<GPUGraph>();
    auto target = CreateCaptureRT(ctx, 4, 1);
    nested_draw::Draw(*consumer, target, {CAPATH("Shaders/Test/S8Read")}, read);

    // Capture actual queue events, without assuming a dedicated compute queue.
    auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
    auto scheduler = ctx.pThreadManager->NewScheduler();
    DeferredGraphTest test{ctx};
#ifdef CA_SHADER_LIFETIME_PROBES
    using namespace graph_dependency;
    auto install = reinterpret_cast<Install>(GetProcAddress(module, "InstallGraphDependencyProbe"));
    require(install != nullptr, "dependency probe unavailable");
    struct Trace
    {
        std::array<graph_dependency::Event, 64> events{};
        size_t used = 0;
        bool overflow = false;
    } writes, reads;
    static thread_local Trace* current = nullptr;
    struct Reset
    {
        graph_dependency::Install install;
        ~Reset() { install(nullptr); current = nullptr; }
    } reset{install};
    install([](graph_dependency::Event const& event) noexcept {
        if (!current) return;
        if (current->used == current->events.size()) current->overflow = true;
        else current->events[current->used++] = event;
    });
    current = &writes;
    auto w = test.Submit(scheduler.get(), producer, "S8 RW texture");
    current = &reads;
    auto r = test.Submit(scheduler.get(), consumer, "S8 sampled texture");
    current = nullptr;
    for (auto const* trace : {&writes, &reads})
        for (auto const& e : std::span(trace->events).first(trace->used))
            CA_LOG("[S8 dependency] {} event={} resource={} queue={} producer={} point={}",
                trace == &writes ? "write" : "read", int(e.kind), static_cast<void const*>(e.resource), int(e.queue), int(e.producer), e.value);
    require(!writes.overflow && !reads.overflow, "dependency trace overflow");
    require(w.deferred && r.deferred, "synchronous fallback, unable to verify deferred dependencies");
    auto unique = static_cast<GPUResourceAccess const*>(nullptr);
    for (auto const& a : std::span(writes.events).first(writes.used))
    {
        if (a.kind != graph_dependency::Kind::Publish || !a.resource) continue;
        for (auto const& b : std::span(reads.events).first(reads.used))
        {
            if (b.kind != graph_dependency::Kind::Publish || b.resource != a.resource ||
                b.value != r.points.Value(b.queue) || a.value != w.points.Value(a.queue)) continue;
            require(!unique || unique == a.resource, "multiple shared resources");
            unique = a.resource;
            bool waited = std::any_of(reads.events.begin(), reads.events.begin()+reads.used, [&](auto const& e) {
                return e.kind == graph_dependency::Kind::Wait && e.queue == b.queue &&
                    e.producer == a.queue && e.value >= a.value;
            });
            if (a.queue == b.queue) require(b.value > a.value, "same-queue order");
            else require(waited, "missing GPU dependency");
            CA_LOG("[S8 dependency] shared texture producer {}@{} reader {}@{} GPU wait={}",
                int(a.queue), a.value, int(b.queue), b.value, waited);
        }
    }
    require(unique != nullptr, "no matching texture publication");
#else
    require(GetProcAddress(module, "InstallGraphDependencyProbe") == nullptr,
        "ordinary build must not export InstallGraphDependencyProbe");
    auto w = test.Submit(scheduler.get(), producer, "S8 RW texture");
    auto r = test.Submit(scheduler.get(), consumer, "S8 sampled texture");
    (void)w;
    (void)r;
    CA_LOG("[S8 dependency] ordinary build; shader bindings and sampled pixels verified");
#endif
    require(WaitGraphPoints(backend, test.points, 10000000000ull) == GPUWaitStatus::Complete, "texture read timed out");
    bool ok = false;
    auto pixels = ReadbackRGBA(ctx, target, 4, 1, &ok);
    require(ok, "texture readback failed");
    for (uint32_t x = 0; x < 4; ++x)
    {
        auto color = PixelAtRGBA(pixels, 4, 1, float(x), 0);
        CA_LOG("[S8 dependency] pixel {} rgba={},{},{},{}", x, color[0], color[1], color[2], color[3]);
        require(color == std::array<uint8_t,4>{uint8_t(31 + 48*x), uint8_t(207 - 32*x), 83, 255}, "wrong sampled texel");
    }
}
