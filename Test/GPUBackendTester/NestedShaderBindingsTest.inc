namespace nested_draw
{
    using Pixel = std::array<uint8_t, 4>;
    using Block = castl::shared_ptr<ShaderStruct>;
    using Cursor = ShaderParameters::Cursor;
    using Mode = ETextureSamplerAddressMode;
    constexpr Mode repeat = Mode::eRepeat, mirror = Mode::eMirroredRepeat, clamp = Mode::eClampToEdge;
    constexpr std::array<Mode, 3> primary{ repeat, mirror, clamp };
    constexpr std::array<Mode, 3> secondary{ mirror, clamp, repeat };
    using TextureIds = std::array<size_t, 12>;
    constexpr TextureIds ordered{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
    constexpr TextureIds swapped{ 0, 1, 2, 9, 4, 5, 6, 7, 8, 3, 10, 11 };

    // The shaders generate a full-screen triangle from SV_VertexID. This pass
    // needs no vertex upload, including when it consumes the compute output.
    void Draw(GPUGraph& graph, ImageHandle const& target, ShaderInfo const& shader, Block const& scene)
    {
        graph.Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 1, 0)))
            .SetShaderInfo(shader).SetParam(CANAME("scene"), scene)
            .Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
    }

    struct Expected
    {
        char const* path;
        Pixel rgba;
    };

    std::string Color(Pixel p)
    {
        return std::to_string(p[0]) + "," + std::to_string(p[1]) + "," +
            std::to_string(p[2]) + "," + std::to_string(p[3]);
    }

    Pixel Scalar(uint8_t byte) { return { byte, 0, 0, 255 }; }

    void BindSampler(Cursor field, Mode mode)
    {
        field.SetSampler(TextureSamplerDescriptor::Create(ETextureSamplerFilterMode::eNearest, mode));
    }

    struct Fixture
    {
        TestContext& ctx;
        // Keep the original five S8 colors. S12 uses IDs 0..11 for the array
        // and two independent textures for the adjacent first and last fields.
        static constexpr std::array<uint8_t, 14> reds{
            17, 63, 109, 155, 201, 32, 78, 124, 170, 216, 47, 93, 139, 185 };
        std::array<ImageHandle, reds.size()> images;
        std::array<std::array<Pixel, 4>, reds.size()> texels;

        void Submit(castl::shared_ptr<GPUGraph> const& graph, std::string const& name)
        {
            auto scheduler = ctx.pThreadManager->NewScheduler();
            auto result = graphics_backend::ExecuteGraphDeferred(*ctx.pGPUBackend, scheduler.get(), graph);
            if (result.status != GraphStatus::Success || result.error != GraphError::None || !result.submissions)
                throw std::runtime_error(name + " failed submission, error=" + std::to_string(int(result.error)));
            if (!result.IsComplete() && (!result.deferred ||
                WaitGraphPoints(*ctx.pGPUBackend, result.points, 10000000000ull) != GPUWaitStatus::Complete))
                throw std::runtime_error(name + " completion not observed");
        }

        explicit Fixture(TestContext& context) : ctx(context)
        {
            auto graph = castl::make_shared<GPUGraph>();
            constexpr uint8_t greens[]{ 23, 81, 139, 197 };
            for (size_t id = 0; id < images.size(); ++id)
            {
                auto texture = ctx.pGPUBackend->CreateGPUTexture(
                    GPUTextureDescriptor::Create(4, 1, ETextureFormat::E_R8G8B8A8_UNORM),
                    ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
                if (!texture) throw std::runtime_error("Missing nested texture " + std::to_string(id));
                images[id] = ImageHandle(texture);
                for (size_t x = 0; x < texels[id].size(); ++x)
                    texels[id][x] = { reds[id], greens[x], 53, 255 };
                graph->ScheduleData(images[id], texels[id]);
            }
            Submit(graph, "Nested texture upload");
        }

        Block Scene(cacore::NameHash const& type)
        {
            auto scene = ctx.pGPUBackend->CreateShaderStruct(type);
            if (!scene || !scene->Parameters())
                throw std::runtime_error(std::string("Missing layout for ") + type.c_str());
            return scene;
        }

        void BindImage(Cursor field, size_t id) const
        {
            field.SetImage(images[id], GPUTextureView::CreateDefaultForSampling(ETextureFormat::E_R8G8B8A8_UNORM));
        }

        // With u = 1.375, repeat gives .375, mirror .625, and clamp the last texel.
        // Read only the input table here, independently of all binding cursors.
        Pixel Sample(size_t id, Mode mode) const
        {
            return texels[id][mode == repeat ? 1 : mode == mirror ? 2 : 3];
        }

        void Check(std::string const& name, ShaderInfo const& shader, Block const& scene,
            std::initializer_list<Expected> expected)
        {
            auto width = static_cast<uint32_t>(expected.size());
            auto target = CreateCaptureRT(ctx, width, 1);
            if (!target.GetExternalManagedTexture()) throw std::runtime_error(name + " missing target");
            auto graph = castl::make_shared<GPUGraph>();
            Draw(*graph, target, shader, scene);
            Submit(graph, name);
            bool ok = false;
            auto pixels = ReadbackRGBA(ctx, target, width, 1, &ok);
            if (!ok) throw std::runtime_error(name + " readback failed");
            uint32_t x = 0;
            std::string line = "[nested-draw] " + name;
            for (auto const& item : expected)
            {
                auto actual = PixelAtRGBA(pixels, width, 1, float(x), 0);
                if (actual != item.rgba)
                    throw std::runtime_error(name + " x=" + std::to_string(x) + " " + item.path +
                        " expected=" + Color(item.rgba) + " actual=" + Color(actual));
                line += " " + std::string(item.path) + "=" + Color(actual);
                ++x;
            }
            std::cout << line << std::endl;
        }

        void Resources(char const* name, std::array<size_t, 3> ids, std::array<Mode, 3> modes)
        {
            auto scene = Scene(CANAME("S8ResourcesRoot"));
            auto root = scene->Parameters()->Root();
            BindImage(root.Field("first"), 0);
            BindImage(root.Field("last"), 4);
            for (size_t i = 0; i < 3; ++i)
            {
                auto mat = root.Field("mats").Element(i);
                BindImage(mat.Field("tex"), ids[i]);
                BindSampler(mat.Field("samp"), modes[i]);
            }
            Check(name, { CAPATH("Shaders/Test/S8Resources") }, scene, {
                { "first", Sample(0, modes[1]) },
                { "mats[0]", Sample(ids[0], modes[0]) },
                { "mats[1]", Sample(ids[1], modes[1]) },
                { "mats[2]", Sample(ids[2], modes[2]) },
                { "last", Sample(4, modes[1]) }
            });
        }

        void Single(char const* name, std::array<size_t, 4> ids)
        {
            auto scene = Scene(CANAME("S8SingleRoot"));
            auto root = scene->Parameters()->Root();
            auto item = root.Field("item");
            constexpr uint8_t lead = 35, rough = 123, end = 233;
            constexpr Pixel tint{ 46, 97, 148, 199 };
            root.Field("lead").Set(lead / 255.f);
            root.Field("end").Set(end / 255.f);
            item.Field("tint").Set(std::array<float, 4>{
                tint[0] / 255.f, tint[1] / 255.f, tint[2] / 255.f, tint[3] / 255.f });
            item.Field("rough").Set(rough / 255.f);
            BindSampler(item.Field("samp"), mirror);
            for (size_t i = 0; i < 4; ++i)
                BindImage(item.Field("tex").Element(i), ids[i]);
            Check(name, { CAPATH("Shaders/Test/S8Single") }, scene, {
                { "lead", Scalar(lead) }, { "item.tint", tint }, { "item.rough", Scalar(rough) },
                { "tex[0]", Sample(ids[0], mirror) }, { "tex[1]", Sample(ids[1], mirror) },
                { "tex[2]", Sample(ids[2], mirror) }, { "tex[3]", Sample(ids[3], mirror) },
                { "end", Scalar(end) }
            });
        }

        void Boundary(char const* name, std::array<size_t, 3> ids, std::array<Mode, 3> modes)
        {
            auto scene = Scene(CANAME("S8BoundaryRoot"));
            auto root = scene->Parameters()->Root();
            constexpr uint8_t lead = 13, end = 241, scale[]{ 55, 113, 171 };
            root.Field("lead").Set(lead / 255.f);
            root.Field("end").Set(end / 255.f);
            char const* paths[]{ "value", "cb", "nested" };
            for (size_t i = 0; i < 3; ++i)
            {
                auto child = root.Field(paths[i]);
                child.Field("scale").Set(scale[i] / 255.f);
                BindImage(child.Field("tex"), ids[i]);
                BindSampler(child.Field("samp"), modes[i]);
            }
            Check(name, { CAPATH("Shaders/Test/S8Boundary") }, scene, {
                { "lead", Scalar(lead) },
                { "value.scale", Scalar(scale[0]) }, { "value", Sample(ids[0], modes[0]) },
                { "cb.scale", Scalar(scale[1]) }, { "cb", Sample(ids[1], modes[1]) },
                { "nested.scale", Scalar(scale[2]) }, { "nested", Sample(ids[2], modes[2]) },
                { "end", Scalar(end) }
            });
        }

        void Samplers(char const* name, std::array<size_t, 2> ids,
            std::array<Mode, 3> outer, std::array<Mode, 3> inner)
        {
            auto scene = Scene(CANAME("S8SamplersRoot"));
            auto root = scene->Parameters()->Root();
            auto nested = root.Field("nested");
            BindImage(root.Field("tex"), ids[0]);
            BindImage(nested.Field("tex"), ids[1]);
            for (size_t i = 0; i < 3; ++i)
            {
                BindSampler(root.Field("samp").Element(i), outer[i]);
                BindSampler(nested.Field("samp").Element(i), inner[i]);
            }
            Check(name, { CAPATH("Shaders/Test/S8Samplers") }, scene, {
                { "samp[0]", Sample(ids[0], outer[0]) }, { "samp[1]", Sample(ids[0], outer[1]) },
                { "samp[2]", Sample(ids[0], outer[2]) }, { "nested.samp[0]", Sample(ids[1], inner[0]) },
                { "nested.samp[1]", Sample(ids[1], inner[1]) }, { "nested.samp[2]", Sample(ids[1], inner[2]) }
            });
        }

        void Multi(char const* name, TextureIds const& ids)
        {
            auto scene = Scene(CANAME("S12MultiRoot"));
            auto root = scene->Parameters()->Root();
            BindImage(root.Field("first"), 12);
            BindImage(root.Field("last"), 13);
            BindSampler(root.Field("samp"), mirror);
            for (size_t i = 0; i < 3; ++i)
                for (size_t j = 0; j < 4; ++j)
                    BindImage(root.Field("tex").Element(i).Element(j), ids[4 * i + j]);
            Check(name, { CAPATH("Shaders/Test/S12Multi") }, scene, {
                { "first", Sample(12, mirror) },
                { "tex[0][0]", Sample(ids[0], mirror) }, { "tex[0][1]", Sample(ids[1], mirror) },
                { "tex[0][2]", Sample(ids[2], mirror) }, { "tex[0][3]", Sample(ids[3], mirror) },
                { "tex[1][0]", Sample(ids[4], mirror) }, { "tex[1][1]", Sample(ids[5], mirror) },
                { "tex[1][2]", Sample(ids[6], mirror) }, { "tex[1][3]", Sample(ids[7], mirror) },
                { "tex[2][0]", Sample(ids[8], mirror) }, { "tex[2][1]", Sample(ids[9], mirror) },
                { "tex[2][2]", Sample(ids[10], mirror) }, { "tex[2][3]", Sample(ids[11], mirror) },
                { "last", Sample(13, mirror) }
            });
        }

        void Mixed(char const* name, TextureIds const& ids, std::array<Mode, 3> modes)
        {
            auto scene = Scene(CANAME("S12MixedRoot"));
            auto root = scene->Parameters()->Root();
            constexpr uint8_t lead = 11, end = 245, rough[]{ 52, 116, 180 };
            constexpr Pixel tint[]{ { 19, 37, 55, 73 }, { 85, 103, 121, 139 }, { 151, 169, 187, 205 } };
            root.Field("lead").Set(lead / 255.f);
            root.Field("end").Set(end / 255.f);
            for (size_t i = 0; i < 3; ++i)
            {
                auto mat = root.Field("mats").Element(i);
                auto t = tint[i];
                mat.Field("tint").Set(std::array<float, 4>{
                    t[0] / 255.f, t[1] / 255.f, t[2] / 255.f, t[3] / 255.f });
                mat.Field("rough").Set(rough[i] / 255.f);
                BindSampler(mat.Field("samp"), modes[i]);
                for (size_t j = 0; j < 4; ++j)
                    BindImage(mat.Field("tex").Element(j), ids[4 * i + j]);
            }
            Check(name, { CAPATH("Shaders/Test/S12Mixed") }, scene, {
                { "lead", Scalar(lead) },
                { "mats[0].tint", tint[0] }, { "mats[0].rough", Scalar(rough[0]) },
                { "mats[0].tex[0]", Sample(ids[0], modes[0]) }, { "mats[0].tex[1]", Sample(ids[1], modes[0]) },
                { "mats[0].tex[2]", Sample(ids[2], modes[0]) }, { "mats[0].tex[3]", Sample(ids[3], modes[0]) },
                { "mats[1].tint", tint[1] }, { "mats[1].rough", Scalar(rough[1]) },
                { "mats[1].tex[0]", Sample(ids[4], modes[1]) }, { "mats[1].tex[1]", Sample(ids[5], modes[1]) },
                { "mats[1].tex[2]", Sample(ids[6], modes[1]) }, { "mats[1].tex[3]", Sample(ids[7], modes[1]) },
                { "mats[2].tint", tint[2] }, { "mats[2].rough", Scalar(rough[2]) },
                { "mats[2].tex[0]", Sample(ids[8], modes[2]) }, { "mats[2].tex[1]", Sample(ids[9], modes[2]) },
                { "mats[2].tex[2]", Sample(ids[10], modes[2]) }, { "mats[2].tex[3]", Sample(ids[11], modes[2]) },
                { "end", Scalar(end) }
            });
        }
    };
}

void TestNestedShaderBindings(TestContext& ctx)
{
    using namespace nested_draw;
    Fixture test(ctx);
    test.Resources("resources", { 1, 2, 3 }, primary);
    test.Resources("resources/swap-textures", { 3, 2, 1 }, primary);
    test.Resources("resources/swap-samplers", { 1, 2, 3 }, { clamp, mirror, repeat });
    test.Single("single", { 0, 1, 2, 3 });
    test.Single("single/swap-textures", { 3, 1, 2, 0 });
    test.Boundary("Boundary", { 0, 1, 2 }, primary);
    test.Boundary("Boundary/swap-textures", { 2, 1, 0 }, primary);
    test.Boundary("Boundary/swap-samplers", { 0, 1, 2 }, { clamp, mirror, repeat });
    test.Samplers("samplers", { 0, 1 }, primary, secondary);
    test.Samplers("samplers/swap-textures", { 1, 0 }, primary, secondary);
    // Swap 0 and 2 in one space at a time. Across these runs each of the six
    // sampler slots has a distinct sequence of expected green values.
    test.Samplers("samplers/swap-outer", { 0, 1 }, { clamp, mirror, repeat }, secondary);
    test.Samplers("samplers/swap-inner", { 0, 1 }, primary, { repeat, clamp, mirror });
    test.Multi("multi", ordered);
    test.Multi("multi/swap-textures", swapped);
    test.Mixed("mixed", ordered, primary);
    test.Mixed("mixed/swap-textures", swapped, primary);
    test.Mixed("mixed/swap-samplers", ordered, { clamp, mirror, repeat });
}
