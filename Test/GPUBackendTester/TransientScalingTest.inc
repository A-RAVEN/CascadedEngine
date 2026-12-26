#include "TransientScalingStages.h"

namespace transient_fixture
{
    using Words = std::vector<uint32_t>;

    void Require(bool ok, char const* message)
    {
        if (!ok) throw std::runtime_error(std::string("TestTransientScaling: ") + message);
    }

    uint32_t Number(char const* field)
    {
        auto value = std::getenv(field);
        Require(value && *value, field);
        uint32_t result{};
        auto end = value + std::strlen(value);
        auto parsed = std::from_chars(value, end, result);
        Require(parsed.ec == std::errc{} && parsed.ptr == end, field);
        return result;
    }

    int64_t Now()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    uint32_t CountWords(uint32_t bytes) { return bytes / 4 + uint32_t(bytes % 4 != 0); }

    uint32_t Narrow(uint64_t value)
    {
        Require(value <= UINT32_MAX, "workload exceeds a 32-bit graph field");
        return static_cast<uint32_t>(value);
    }

    struct Settings
    {
        std::string kind;
        uint32_t size, height, count, seed, reps;
        bool detail, rename;
        bool Image() const { return kind == "image" || kind == "sampled" || kind == "stagger-image" || kind == "sampled-stagger"; }
        bool Queue() const { return kind == "queue" || kind == "queue-independent"; }
        bool Frequency() const { return kind == "frequency" || kind == "frequency-hot"; }
        bool Mixed() const { return kind == "mixed" || kind == "mixed-grouped"; }
    };

    struct ExpectedRange
    {
        uint32_t start, words, bytes, base, bias;
    };

    struct Work
    {
        Settings const& config;
        CRenderBackend& backend;
        uint32_t rep, index;
        castl::shared_ptr<GPUGraph> graph;
        BufferHandle output;
        uint32_t outputWords = 0;
        std::vector<ExpectedRange> ranges;
        uint32_t stages = 0, uploads = 0, dispatches = 0, draws = 0, ops = 0;
        uint64_t uploadHash = 14695981039346656037ull;
        uint64_t uploadBytes = 0, sum = 0, weighted = 0, mismatch = 0, readWords = 0;
        int64_t buildStart = 0, buildEnd = 0, submitStart = 0, submitEnd = 0;
        int64_t waitStart = 0, waitEnd = 0, readStart = 0, readEnd = 0;
        GraphSubmissionResult submission;
        bool verified = false, success = false, readyForRead = false;
        char const* wait = "none";

        uint32_t Base(uint32_t id) const { return config.seed + 65537u * id; }
        static uint64_t Identity(BufferHandle const& buffer)
        {
            return buffer.IsIntternal() ? buffer.GetKey().GetHash()
                : reinterpret_cast<uintptr_t>(buffer.GetExternalManagedBuffer().get());
        }

        void Operation(char const* name, uint32_t id, uint64_t source, uint64_t destination,
            uint64_t offset, uint64_t bytes, uint32_t parameter = 0)
        {
            if (config.detail)
                std::cout << "[F-AUDIT] event=op rep=" << rep << " graph=" << index << " seq=" << ops
                    << " op=" << name << " id=" << id << " source=" << source << " destination=" << destination
                    << " offset=" << offset << " bytes=" << bytes << " parameter=" << parameter << '\n';
            ++ops;
        }

        BufferHandle External(uint32_t words)
        {
            auto value = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(words, 4),
                EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
            Require(bool(value), "external buffer allocation failed");
            return BufferHandle(value);
        }

        void Output(uint32_t words)
        {
            outputWords = words;
            output = External(words);
            Operation("output", 0, 0, Identity(output), 0, uint64_t(words) * 4);
        }

        BufferHandle Local(uint32_t id, uint32_t bytes, bool raw)
        {
            // Odd pure transfers retain the original byte-stride descriptor. Visible
            // companions use a shader-readable uint array with a partially used tail.
            auto name = config.rename ? "alternate-input-" + std::to_string(id) :
                "scaling-buffer-" + std::to_string(config.count - 1 - id);
            BufferHandle result{cacore::NameHash(name.c_str())};
            uint32_t stride = raw && bytes % 4 ? 1 : 4;
            uint32_t elements = stride == 1 ? bytes : CountWords(bytes);
            graph->AllocBuffer(result, GPUBufferDescriptor::Create(elements, stride));
            Operation("alloc", id, 0, Identity(result), 0, uint64_t(elements) * stride, stride);
            return result;
        }

        void Upload(uint32_t id, BufferHandle const& target, void const* data, uint32_t bytes, uint32_t offset = 0)
        {
            graph->ScheduleData(target, data, bytes, offset);
            ++uploads;
            uploadBytes += bytes;
            Operation("upload", id, 0, Identity(target), offset, bytes);
        }

        void Payload(uint32_t id, BufferHandle const& target, uint32_t bytes, uint32_t base, bool pad)
        {
            Words data(CountWords(bytes));
            for (uint32_t j = 0; j < data.size(); ++j) data[j] = base + j;
            if (pad && bytes % 4)
            {
                uint32_t zero = 0;
                Upload(id, target, &zero, sizeof(zero), bytes - bytes % 4);
            }
            Upload(id, target, data.data(), bytes);
        }

        void Consume(ComputeBatch& batch, uint32_t id, BufferHandle const& source,
            uint32_t bytes, uint32_t offset, uint32_t bias)
        {
            auto words = CountWords(bytes);
            auto params = backend.CreateShaderStruct(CANAME("ScalingBufferParams"));
            Require(bool(params), "ScalingBufferParams unavailable");
            // Map to two dimensions so the 80 MiB upload stays a single request while
            // each dispatch dimension stays within both backends' group-count limits.
            auto groups = (uint64_t(words) + 63) / 64;
            uint32_t gx = static_cast<uint32_t>((std::min)(groups, uint64_t{4096}));
            uint32_t gy = static_cast<uint32_t>((groups + gx - 1) / gx);
            Require(gy <= 65535, "dispatch exceeds portable Y dimension");
            params->SetBuffer(CANAME("source"), source).SetBuffer(CANAME("result"), output)
                .SetValue(CANAME("words"), words).SetValue(CANAME("destination"), offset)
                .SetValue(CANAME("increment"), bias).SetValue(CANAME("rowWidth"), gx * 64u);
            batch.Dispatch({CAPATH("Shaders/Test/TestTransientScalingBuffer")}, "consume", gx, gy, 1,
                {{CANAME("scalingBuffer"), params}});
            Operation("dispatch", id, Identity(source), Identity(output), uint64_t(offset) * 4, bytes, bias);
            ++dispatches;
        }

        void Buffers()
        {
            bool const raw = config.kind == "transfer";
            auto bytesFor = [&](uint32_t id) {
                if (config.kind == "burst" && index == 1) return 256u;
                return config.Mixed() && (id % 2) ? config.height : config.size;
            };
            std::vector<uint32_t> order, offsets(config.count);
            uint64_t words = 0;
            for (uint32_t i = 0; i < config.count; ++i)
            {
                order.push_back(i);
                offsets[i] = Narrow(words);
                words += CountWords(bytesFor(i));
            }
            if (config.kind == "mixed-grouped")
                std::stable_partition(order.begin(), order.end(), [](uint32_t i) { return i % 2 == 0; });
            if (!raw) Output(Narrow(words));
            std::vector<BufferHandle> inputs(config.count);
            auto create = [&](uint32_t i) {
                auto bytes = bytesFor(i);
                inputs[i] = Local(i, bytes, raw);
                if (raw)
                {
                    // A monolithic and a split replay send exactly the same byte stream,
                    // including when a chunk ends in the middle of a word.
                    std::vector<uint8_t> data(bytes);
                    uint64_t start = uint64_t(i) * bytes;
                    for (uint32_t j = 0; j < bytes; ++j)
                    {
                        auto at = start + j;
                        data[j] = static_cast<uint8_t>(config.seed + at + 17 * (at >> 8));
                        uploadHash = (uploadHash ^ data[j]) * 1099511628211ull;
                    }
                    Upload(i, inputs[i], data.data(), bytes);
                }
                else Payload(i, inputs[i], bytes, Base(i), true);
            };
            bool const interleave = config.kind == "lifetime";
            if (!interleave) for (auto i : order) create(i);
            if (raw) return;
            auto together = ComputeBatch::New(false);
            for (auto i : order)
            {
                if (interleave) create(i);
                uint32_t id = config.kind == "frequency-hot" ? i % (std::max)(1u, config.count / 4) : i;
                uint32_t bytes = bytesFor(id);
                uint32_t base = Base(id), bias = i + 1;
                bool const separate = config.Frequency() || interleave || config.kind == "live-together";
                if (config.Frequency())
                {
                    base += 17u * (i + 1);
                    Payload(id, inputs[id], bytes, base, true);
                }
                auto single = ComputeBatch::New(false);
                Consume(separate ? single : together, id, inputs[id], bytes, offsets[i], bias);
                if (separate) graph->Comp(single);
                ranges.push_back({offsets[i], CountWords(bytes), bytes, base, bias});
            }
            if (!interleave && !config.Frequency() && config.kind != "live-together") graph->Comp(together);
        }

        void Images()
        {
            uint32_t const w = config.size, h = config.height;
            Require(w >= 3 && w <= INT_MAX && h <= INT_MAX, "image does not support three draw regions");
            bool const sampled = config.kind == "sampled" || config.kind == "sampled-stagger";
            bool const stagger = config.kind == "stagger-image" || config.kind == "sampled-stagger";
            if (sampled) Output(Narrow(uint64_t(config.count) * 256));
            std::array<std::array<float, 3>, 3> vertices{{{{-1,-1,.5f}}, {{3,-1,.5f}}, {{-1,3,.5f}}}};
            auto resource = backend.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst, 3, sizeof(vertices[0]));
            Require(bool(resource), "triangle vertices unavailable");
            BufferHandle vertex(resource);
            Upload(0, vertex, vertices.data(), sizeof(vertices));
            auto layout = VertexInputsDescriptor::Create(sizeof(vertices[0]), {
                VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION"))}, false);
            std::vector<ImageHandle> images;
            for (uint32_t i = 0; i < config.count; ++i)
            {
                auto name = config.rename ? "alternate-attachment-" + std::to_string(i) :
                    "scaling-image-" + std::to_string(config.count - 1 - i);
                images.emplace_back(cacore::NameHash(name.c_str()));
                graph->AllocImage(images.back(), GPUTextureDescriptor::Create(w, h, ETextureFormat::E_R32G32B32A32_SFLOAT));
                Operation("image", i, 0, images.back().GetKey().GetHash(), 0, uint64_t(w) * h * 16);
            }
            auto draw = [&](uint32_t i, uint32_t pass) {
                float r = float((config.seed + 37u * i) % 192u + 32u) / 255.f;
                auto attachment = pass ? AttachmentConfig::Create(EAttachmentLoadOp::eLoad, EAttachmentStoreOp::eStore)
                    : AttachmentConfig::Clear(GraphicsClearValue::ClearColor(r,0,1,1), EAttachmentStoreOp::eStore);
                auto x = pass ? w - w / 3 : 0u;
                graph->Rast(RenderPass::New(images[i], attachment)
                    .SetShaderInfo({CAPATH("Shaders/Test/TestNaiveTriangle")})
                    .Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
                        .DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertex).Scissor(x,0,w/3,h).Draw(3))));
                Operation(pass ? "loadDraw" : "clearDraw", i, Identity(vertex), images[i].GetKey().GetHash(), x, w/3, h);
                ++draws;
            };
            auto sample = [&](uint32_t i) {
                if (!sampled) return;
                auto params = backend.CreateShaderStruct(CANAME("ScalingImageParams"));
                Require(bool(params), "ScalingImageParams unavailable");
                params->SetImage(CANAME("source"), images[i], GPUTextureView::CreateDefaultForRenderTarget()).SetBuffer(CANAME("result"), output)
                    .SetValue(CANAME("width"), w).SetValue(CANAME("height"), h).SetValue(CANAME("destination"), 256u * i);
                graph->Comp(ComputeBatch::New(false).Dispatch({CAPATH("Shaders/Test/TestTransientScalingImage")}, "readImage",
                    1, 1, 1, {{CANAME("scalingImage"), params}}));
                Operation("sample", i, images[i].GetKey().GetHash(), Identity(output), i * 1024ull, 1024);
                ++dispatches;
            };
            if (stagger)
            {
                for (uint32_t i = 0; i < config.count; ++i) { draw(i, 0); draw(i, 1); sample(i); }
            }
            else
            {
                for (uint32_t pass = 0; pass < 2; ++pass)
                    for (uint32_t i = 0; i < config.count; ++i) draw(i, pass);
                for (uint32_t i = 0; i < config.count; ++i) sample(i);
            }
        }

        void Queue(std::array<BufferHandle, 4>& initial, BufferHandle const& previous)
        {
            Require(config.size % 4 == 0, "queue input requires whole words");
            uint32_t bytes = Narrow(uint64_t(config.size) * config.count);
            uint32_t words = bytes / 4;
            // Independent graphs share no logical buffers. The chain issues
            // exactly the same upload per graph and reads the preceding output.
            initial[index] = External(words);
            Payload(index, initial[index], bytes, Base(index), false);
            Output(words);
            bool const chain = config.kind == "queue";
            auto const& input = chain && index > 0 ? previous : initial[index];
            auto batch = ComputeBatch::New(index % 2 == 1);
            Consume(batch, index, input, bytes, 0, index + 1);
            graph->Comp(batch);
            uint32_t const bias = chain ? (index + 1) * (index + 2) / 2 : index + 1;
            ranges.push_back({0, words, bytes, Base(chain ? 0 : index), bias});
        }

        void Compare(Words const& data, uint32_t j, uint32_t expected)
        {
            uint32_t actual = data[j];
            sum += actual;
            weighted += uint64_t(j + 1) * actual;
            if (actual != expected)
            {
                if (!mismatch)
                    std::cout << "[F-AUDIT] event=mismatch rep=" << rep << " graph=" << index << " word=" << j
                        << " actual=" << actual << " expected=" << expected << std::endl;
                ++mismatch;
            }
            ++readWords;
        }

        void Check()
        {
            if (!outputWords) return;
            Words data(outputWords, 0xa5c39b18u);
            auto token = backend.Readback(output, {reinterpret_cast<uint8_t*>(data.data()), data.size() * sizeof(uint32_t)});
            Require(bool(token), "readback token unavailable");
            token->Wait();
            Require(token->IsReady(), "readback incomplete");
            if (config.Image())
            {
                for (uint32_t j = 0; j < outputWords; ++j)
                {
                    uint32_t sx = (uint64_t(2 * (j % 16) + 1) * config.size) / 32;
                    uint32_t clear = (config.seed + 37u * (j / 256)) % 192u + 32u;
                    uint32_t expected = sx < config.size / 3 || sx >= config.size - config.size / 3
                        ? 0xff0000ffu : 0xffff0000u | clear;
                    Compare(data, j, expected);
                }
            }
            else for (auto const& range : ranges)
            {
                for (uint32_t j = 0; j < range.words; ++j)
                {
                    uint32_t word = range.base + j;
                    if (j + 1 == range.words && range.bytes % 4)
                        word &= (1u << (8u * (range.bytes % 4))) - 1;
                    Compare(data, range.start + j, word + range.bias);
                }
            }
            verified = readWords == outputWords && mismatch == 0;
        }
    };

    std::string Phase(Work const& work, char const* phase)
    {
        return "scaling." + std::to_string(work.rep) + "." + std::to_string(work.index) + "." + phase;
    }

    void Wait(Work& w)
    {
        auto const& r = w.submission;
        bool accepted = r.status == GraphStatus::Success && r.error == GraphError::None &&
            r.submissions && r.submittedMask && r.submittedMask == r.signaledMask &&
            !r.presentAttempts && !r.presentSuccesses;
        w.waitStart = Now();
        if (!r.points.Empty())
        {
            auto status = WaitGraphPoints(w.backend, r.points, 60'000'000'000ull);
            w.wait = status == GPUWaitStatus::Complete ? "complete" : "failed";
            accepted = accepted && r.points.owner && r.points.generation;
            for (auto queue : {EGPUQueueType::eDirect, EGPUQueueType::eCompute, EGPUQueueType::eCopy})
                accepted = accepted && (bool(r.points.Value(queue)) == bool(r.submittedMask & uint32_t(queue)));
        }
        else if (r.IsComplete()) w.wait = "complete";
        w.waitEnd = Now();
        bool const completed = std::string_view(w.wait) == "complete";
        if (w.config.detail) gpu_memory_test::Sample(w.backend, Phase(w, completed ? "completed" : "uncompleted"));
        w.readyForRead = accepted && completed;
    }

    // Form a common, separately measured verification suffix after every
    // original completion observation. Vulkan readback requires graphics ownership.
    void Mirror(std::vector<Work>& jobs, TaskScheduler* scheduler)
    {
        auto& first = jobs.front();
        auto graph = castl::make_shared<GPUGraph>();
        auto batch = ComputeBatch::New(false);
        std::vector<BufferHandle> mirrors;
        for (auto& w : jobs)
        {
            if (!w.readyForRead) { mirrors.emplace_back(); continue; }
            mirrors.push_back(w.External(w.outputWords));
            auto params = w.backend.CreateShaderStruct(CANAME("ScalingBufferParams"));
            Require(bool(params), "missing mirror parameters");
            uint32_t gx = (std::min)(4096u, (w.outputWords - 1) / 64 + 1);
            uint32_t row = gx * 64;
            params->SetBuffer(CANAME("source"), w.output).SetBuffer(CANAME("result"), mirrors.back())
                .SetValue(CANAME("words"), w.outputWords).SetValue(CANAME("destination"), 0u)
                .SetValue(CANAME("increment"), 0u).SetValue(CANAME("rowWidth"), row);
            batch.Dispatch({CAPATH("Shaders/Test/TestTransientScalingBuffer")}, "consume", gx,
                (w.outputWords - 1) / row + 1, 1, {{CANAME("scalingBuffer"), params}});
            std::cout << "[F-AUDIT] event=mirrorBind rep=" << w.rep << " graph=" << w.index
                << " source=" << w.Identity(w.output) << " target=" << w.Identity(mirrors.back())
                << " words=" << w.outputWords << std::endl;
        }
        if (std::none_of(jobs.begin(), jobs.end(), [](auto const& w){ return w.readyForRead; })) return;
        graph->Comp(batch);
        const auto start = Now();
        auto r = ExecuteGraphDeferred(first.backend, scheduler, graph);
        const auto submitted = Now();
        Require(r.status == GraphStatus::Success && r.submittedMask == r.signaledMask && r.submissions &&
            r.points.Value(EGPUQueueType::eDirect), "verification mirror not submitted");
        Require(WaitGraphPoints(first.backend, r.points, 60'000'000'000ull) == GPUWaitStatus::Complete,
            "verification mirror not complete");
        const auto end = Now();
        std::cout << "[F-AUDIT] event=mirror rep=" << first.rep << " direct=" << r.points.Value(EGPUQueueType::eDirect)
            << " compute=" << r.points.Value(EGPUQueueType::eCompute) << " start=" << start
            << " submitted=" << submitted << " end=" << end << std::endl;
        for (size_t i = 0; i < jobs.size(); ++i)
            if (jobs[i].readyForRead) jobs[i].output = std::move(mirrors[i]);
    }

    void Finish(Work& w)
    {
        auto const& r = w.submission;
        w.readStart = Now();
        if (w.readyForRead)
        {
            try { w.Check(); }
            catch (std::exception const& e) { std::cerr << "[F-ERROR] readback " << e.what() << std::endl; }
        }
        w.readEnd = Now();
        w.success = w.readyForRead && (!w.outputWords || w.verified);
        std::cout << "[F-AUDIT] event=graph rep=" << w.rep << " graph=" << w.index
            << " stages=" << w.stages << " uploads=" << w.uploads << " uploadBytes=" << w.uploadBytes
            << " dispatches=" << w.dispatches << " draws=" << w.draws << " ops=" << w.ops
            << " status=" << int(r.status) << " error=" << int(r.error) << " submissions=" << r.submissions
            << " submitted=" << r.submittedMask << " signaled=" << r.signaledMask << " completed=" << r.completedMask
            << " direct=" << r.points.Value(EGPUQueueType::eDirect) << " compute=" << r.points.Value(EGPUQueueType::eCompute)
            << " copy=" << r.points.Value(EGPUQueueType::eCopy) << " owner=" << r.points.owner
            << " generation=" << r.points.generation << " streamHash=" << (w.config.kind == "transfer" ? w.uploadHash : 0)
            << " present=" << r.presentAttempts << " deferred=" << int(r.deferred)
            << " wait=" << w.wait << " verified=" << int(w.verified) << " words=" << w.readWords
            << " sum=" << w.sum << " weighted=" << w.weighted << " mismatch=" << w.mismatch
            << " buildStart=" << w.buildStart << " buildEnd=" << w.buildEnd << " buildNs=" << w.buildEnd - w.buildStart
            << " submitStart=" << w.submitStart << " submitEnd=" << w.submitEnd << " submitNs=" << w.submitEnd - w.submitStart
            << " waitStart=" << w.waitStart << " waitEnd=" << w.waitEnd << " waitNs=" << w.waitEnd - w.waitStart
            << " readStart=" << w.readStart << " readEnd=" << w.readEnd << " readNs=" << w.readEnd - w.readStart
            << " ok=" << int(w.success) << std::endl;
    }
}

void TestTransientScaling(TestContext& ctx)
{
    using namespace transient_fixture;
    Settings config{EnvTextA("F_AUDIT_KIND"), Number("F_AUDIT_SIZE"), Number("F_AUDIT_HEIGHT"),
        Number("F_AUDIT_COUNT"), Number("F_AUDIT_SEED"), Number("F_AUDIT_REPS"), EnvTextA("F_AUDIT_DETAIL") == "1",
        EnvTextA("F_AUDIT_RENAME") == "1"};
    Require(config.Image() || config.Queue() || config.Frequency() || config.Mixed() || config.kind == "transfer" ||
        config.kind == "buffer" || config.kind == "compute" || config.kind == "live-together" || config.kind == "lifetime" || config.kind == "burst",
        "unknown F_AUDIT_KIND");
    Require(config.size && config.height && config.count && config.reps && config.reps < UINT32_MAX, "empty workload");
    auto& backend = *ctx.pGPUBackend;
    auto adapter = QueryExternalTextures(backend);
    int64_t slots = -1;
    if (config.detail)
    {
        auto initial = gpu_memory_test::Sample(backend, "scaling.baseline");
        Require(initial.status == gpu_memory::Status::Ready, "detailed run needs memory statistics");
        slots = static_cast<int64_t>(initial.contexts.size());
    }
    std::cout << "[F-AUDIT] event=case kind=" << config.kind << " size=" << config.size
        << " height=" << config.height << " count=" << config.count << " seed=" << config.seed << " reps=" << config.reps
        << " backend=" << ctx.backendName.c_str() << " vendor=" << adapter.vendorId << " device=" << adapter.deviceId
        << " luid=" << adapter.adapterLuid << " rename=" << config.rename << " slots=" << slots << " detail=" << config.detail << std::endl;
    Require(adapter.vendorId && adapter.adapterLuid, "missing selected adapter identity");
    auto scheduler = ctx.pThreadManager->NewScheduler();
    uint32_t perRep = config.Queue() ? 4 : config.kind == "burst" ? 3 : 1;
    uint32_t failures = 0, total = 0;
    for (uint32_t rep = 0; rep <= config.reps; ++rep)
    {
        std::array<BufferHandle, 4> initial;
        BufferHandle previous;
        std::vector<Work> pending;
        pending.reserve(perRep);
        for (uint32_t g = 0; g < perRep; ++g)
        {
            auto& w = pending.emplace_back(Work{config, backend, rep, g});
            std::cout << "[F-AUDIT] event=begin rep=" << rep << " graph=" << g << std::endl;
            w.buildStart = Now();
            w.graph = castl::make_shared<GPUGraph>();
            if (config.Image()) w.Images();
            else if (config.Queue()) w.Queue(initial, previous);
            else w.Buffers();
            w.stages = Narrow(w.graph->GetGraphStages().size());
            w.buildEnd = Now();
            {
                transient_scaling::Stages stages(ctx.backendName.c_str(), rep, g);
                w.submitStart = Now();
                w.submission = ExecuteGraphDeferred(backend, scheduler.get(), w.graph);
                w.submitEnd = Now();
                stages.Finish();
            }
            if (config.detail) gpu_memory_test::Sample(backend, Phase(w, "submitted"));
            w.graph.reset();
            if (config.Queue()) previous = w.output;
            else
            {
                Wait(w);
                Finish(w);
                failures += !w.success;
                // Retire the host's output reference before constructing the next burst or trough.
                w.output = BufferHandle{};
            }
            ++total;
        }
        if (config.Queue())
        {
            for (auto& w : pending) Wait(w);
            Mirror(pending, scheduler.get());
            for (auto& w : pending) { Finish(w); failures += !w.success; }
        }
    }
    if (config.detail) gpu_memory_test::Sample(backend, "scaling.final");
    std::cout << "[F-AUDIT] event=end failures=" << failures << " graphs=" << total << std::endl;
    Require(!failures, "one or more submitted workloads failed");
}
