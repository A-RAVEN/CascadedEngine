// Included by the public ShaderBuild host. Keep compiled and injected
// relationships in separate libraries, with the same programs and layout.
int CheckEntryTables(Path const& root, Path const& work, Backend& vulkan, Backend& d3d12, bool inject)
{
    using namespace ShaderCompilerSlang;
    fs::create_directories(work);
    Require(fs::is_empty(work), "Expected empty membership output");
    cacore::CAModuleManager modules;
    modules.AddModule("ShaderCompilerSlang");
    modules.LinkModules();
    auto* manager = static_cast<cacore::IModuleManager&>(modules).GetInstance<IShaderCompilerManager>();
    Require(manager != nullptr, "Missing shader compiler manager");
    Request request;
    request.root = fs::canonical(root);
    for (auto const& file : fs::directory_iterator(root))
        if (file.path().extension() == ".slang") request.modules.push_back(file.path().filename());
    request.targets = {vk, dx};
    if (auto cache = std::getenv("ENTRY_PROBE_CACHE")) request.cache = cache;
    request.report = [&](Report const& report) {
        size_t layouts = 0, calls = 0;
        for (auto const& event : report.trace.targets)
        {
            layouts += event.layoutCalls;
            calls += event.entryCalls.size();
        }
        std::cout << "CACHE " << Label(report.target) << " " << report.module << " "
            << report.hit << " " << report.trace.links << " " << layouts << " " << calls
            << " " << report.reason << std::endl;
    };
    auto libraries = Compile(*manager, request);
    Require(libraries.size() == 2, "Expected two libraries");
    auto assembleVk = vulkan.Load(vkDll);
    auto assembleDx = d3d12.Load(dxDll);
    for (auto& lib : libraries)
    {
        auto const target = Label(lib.target);
        Validate(lib, lib.target);
        auto invalid = lib;
        auto& item = invalid.modules.front().artifact;
        std::swap(item.result.programs.at(0), item.result.programs.at(1));
        Reject("invalid shader entry", [&] { Validate(invalid, lib.target); });
        for (auto const& module : lib.modules)
        {
            auto const& artifact = module.artifact;
            auto const& programs = artifact.result.programs;
            for (size_t i = 0; i < programs.size(); ++i)
            {
                auto const& p = programs[i];
                Require(!p.data.empty(), "Missing entry bytecode");
                std::cout << "PROGRAM " << target << " " << module.name << " " << i << " "
                    << artifact.layout.entries.at(i) << " " << p.data.size() << "\n";
            }
            auto const& info = artifact.result.m_ReflectionData.m_BindingInfo;
            // Walk the child edges from the root independently of the
            // compiler's parent-based lookup and the backend's flat table.
            auto walk = [&](auto&& self, int id, std::string prefix) -> void {
                auto const& node = info.m_BindingDataHierarchies.at(id);
                auto print = [&](std::string const& path, int kind, ShaderEntryUsage const& usage) {
                    std::cout << "REFLECT " << target << " " << module.name << " " << path << " "
                        << kind << " " << usage.Describe().c_str() << "\n";
                };
                if (node.m_SelfUniformBufferID != -1) print(prefix, 0, node.m_SelfUniformUsage);
                if (!prefix.empty()) prefix += ".";
                for (auto const& field : node.m_Bindings)
                {
                    using Kind = EShaderResourceType;
                    auto type = field.m_ResourceType;
                    int k = type == Kind::eSampler ? 3 :
                        type == Kind::eStructuredBuffer || type == Kind::eRWStructuredBuffer ? 2 : 1;
                    print(prefix + field.m_Name.c_str(), k, field.m_Usage);
                }
                for (int child : node.m_SubBindingHierarchies)
                    self(self, child, prefix + info.m_BindingDataHierarchies.at(child).m_Name.c_str());
            };
            walk(walk, info.m_RootHierarchyID, {});
            auto const& ranges = info.m_NativeUsage.ranges;
            std::cout << "RANGES " << target << " " << module.name << " " << ranges.size() << "\n";
            if (!ranges.empty())
            {
                auto plan = graphics_backend::DescribeShaderBindings(artifact.layout);
                Require(plan.size() == ranges.size(), "Wrong number of native ranges");
                for (size_t i = 0; i < plan.size(); ++i)
                    std::cout << "RANGE " << target << " " << module.name << " " << plan[i].path << " "
                        << unsigned(plan[i].kind) << " " << ranges[i].Describe().c_str() << "\n";
            }
        }
    }
    Build(work / "real/assets", libraries, assembleVk, assembleDx);
    if (!inject) return 0;
    for (auto& lib : libraries)
    {
        for (auto& module : lib.modules)
        {
            auto& artifact = module.artifact;
            auto const n = artifact.result.programs.size();
            Require(n > 65, "Expected high entries");
            auto synthetic = [&](std::string const& path) {
                auto members = ShaderEntryUsage::Exact(n);
                if (path.ends_with("resultData")) return ShaderEntryUsage::Conservative(n);
                if (path.ends_with("lookup")) return members;
                if (path.ends_with("pictures") || path.ends_with("pictures[]"))
                    for (size_t i = 0; i < 32; ++i) members.Include(i);
                else if (path.ends_with("samples"))
                    for (size_t i = 0; i < n; ++i) members.Include(i);
                else
                    for (size_t i : std::vector<size_t>{0, 31, 32, 63, 64, n - 1}) members.Include(i);
                return members;
            };
            auto& info = artifact.result.m_ReflectionData.m_BindingInfo;
            for (auto& node : info.m_BindingDataHierarchies)
            {
                if (node.m_SelfUniformBufferID != -1) node.m_SelfUniformUsage = synthetic(node.m_Name.c_str());
                for (auto& field : node.m_Bindings) field.m_Usage = synthetic(field.m_Name.c_str());
            }
            if (graphics_backend::UsesShaderBindings(artifact.layout))
            {
                size_t i = 0;
                for (auto const& range : graphics_backend::DescribeShaderBindings(artifact.layout))
                    info.m_NativeUsage.ranges.at(i++) = synthetic(range.path);
            }
            auto invalid = ShaderEntryUsage::Exact(n);
            invalid.words.pop_back();
            Require(!invalid.Valid(n), "Accepted short entry set");
            invalid = ShaderEntryUsage::Exact(n);
            Require(!invalid.Contains(n), "Index past end");
            try { invalid.Include(n); throw std::runtime_error("Accepted invalid entry index"); }
            catch (std::out_of_range const&) {}
            if (n % 32)
            {
                invalid.words.back() |= uint32_t{1} << (n % 32);
                Require(!invalid.Valid(n), "Accepted nonzero entry tail");
            }
        }
    }
    Build(work / "synthetic/assets", libraries, assembleVk, assembleDx);
    return 0;
}
