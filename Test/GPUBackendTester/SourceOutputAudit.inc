// Only called from the isolated, explicitly selected TestSourceImporters fixture.
// No filesystem mutation is driven by the classification. All inputs below are fixed
// disposable fixture names, not user paths or an inferred manifest.
namespace source_output_audit
{
    namespace fs = std::filesystem;
    using Bytes = std::vector<unsigned char>;
    using Owner = castl::shared_ptr<resource_management::IResource>;

    void require(bool passed, std::string const& reason)
    {
        if (passed) return;
        std::snprintf(g_errorDetail, sizeof(g_errorDetail), "source retirement: %s", reason.c_str());
        throw std::runtime_error("E_SRCIMPORT_RETIREMENT");
    }

    Bytes contents(fs::path const& path)
    {
        Bytes bytes;
        require(ReadWholeFileBytes(path, &bytes) && !bytes.empty(), path.generic_string());
        return bytes;
    }

    struct History
    {
        std::string source;
        std::string output;
        Owner owner;
        Bytes bytes;
    };

    // Snapshot before ScanSourceDirectory. SerializeAll can destroy the evidence
    // of an external edit even when the importer no longer produces this path.
    struct BeforeScan
    {
        bool rootsMatch;
        bool sourceAbsent;
        Owner owner;
        Bytes bytes;
    };

    enum class Finding { Unknown, WrongRoot, Incomplete, SourceExists, Claimed, Replaced, Edited, Review };

    // Registered last in this isolated fixture. Produce runs after both source
    // importers have published their paths and before the pipeline calls SerializeAll.
    struct BeforeWriteback final : resource_management::ResourceImporter
    {
        std::function<void()> inspect;
        castl::string GetTags() const override { return "source-retirement-audit"; }
        castl::string GetSourceDirectory() const override { return {}; }
        castl::string GetDestDirectory() const override { return {}; }
        resource_management::ResourceImporterProductions* Produce() override
        {
            struct Empty final : resource_management::ResourceImporterProductions
            {
                bool HasNext() override { return false; }
                castl::string NextPath() override { return {}; }
                resource_management::IResource* NextResource() override { return nullptr; }
            };
            if (inspect) inspect();
            return new Empty;
        }
    };

    Finding classify(History const* history, BeforeScan const& before, bool complete,
                     std::vector<std::string> const& produced)
    {
        if (!history || !history->owner || history->bytes.empty() ||
            dynamic_cast<resource_management::IPublishedResource*>(history->owner.get()))
            return Finding::Unknown;
        if (!before.rootsMatch) return Finding::WrongRoot;
        if (!complete) return Finding::Incomplete;
        if (!before.sourceAbsent) return Finding::SourceExists;
        for (auto const& path : produced)
            if (_stricmp(history->output.c_str(), path.c_str()) == 0) return Finding::Claimed;
        if (before.owner.get() != history->owner.get()) return Finding::Replaced;
        if (before.bytes != history->bytes) return Finding::Edited;
        return Finding::Review;
    }

    template<class ReportRound>
    void run(TestContext& ctx, fs::path const& source, fs::path const& root, fs::path const& readings,
             ReportRound reportRound)
    {
        auto& registry = *ctx.pResourceManagingSystem;
        auto read = [&](std::string const& key) { return ReadProbeValue(readings, key.c_str()); };
        auto observe = [&](std::string const& input, std::string const& output, std::string const& key) {
            auto owner = registry.GetResource(output);
            require(fs::is_regular_file(source / input) && read(key) == output && owner, "round 3: " + output);
            return History{input, output, owner, contents(root / output)};
        };
        auto texture = observe("Images/A/Test.png", "Images/A/Test.tex", "png_round3_path_1");
        auto edited = observe("Images/A/Test1.png", "Images/A/Test1.tex", "png_round3_path_2");
        auto replaced = observe("Images/A/Test2.png", "Images/A/Test2.tex", "png_round3_path_3");
        auto retained = observe("Images/A/Test3.png", "Images/A/Test3.tex", "png_round3_path_4");
        auto mesh = observe("Models/B.obj", "Models/B.mesh", "obj_round3_path_0");
        auto held = source.parent_path() / "held";
        require(fs::create_directory(held), "temporary holding directory");
        for (auto const* entry : {&texture, &edited, &replaced, &mesh})
            fs::rename(source / entry->source, held / fs::path(entry->source).filename());

        auto altered = edited.bytes;
        altered.back() ^= 1;
        require(WriteWholeFileBytes(root / edited.output, altered), "external edit");
        require(replaced.bytes == retained.bytes && replaced.owner.get() != retained.owner.get(),
            "need equal files from distinct resources");
        require(registry.ReleaseResource(replaced.output), "replace registration");
        registry.RegisterResource(replaced.output, retained.owner);

        auto snapshot = [&](History const& entry, fs::path const& effectiveRoot) {
            bool rootsMatch = fs::is_directory(effectiveRoot) && fs::equivalent(source, effectiveRoot)
                && fs::equivalent(root, registry.GetResourceRootPath());
            return BeforeScan{rootsMatch, !fs::exists(effectiveRoot / entry.source),
                registry.GetResource(entry.output), contents(root / entry.output)};
        };
        auto texBefore = snapshot(texture, source);
        auto meshBefore = snapshot(mesh, source);
        auto editedBefore = snapshot(edited, source);
        auto replacedBefore = snapshot(replaced, source);
        auto retainedBefore = snapshot(retained, source);
        auto missingRoot = snapshot(texture, held / "missing");
        auto otherRoot = snapshot(texture, held);

        auto verifyClaims = [&] {
            require(read("png_round4_count") == "3" && read("obj_round4_count") == "0"
                && read("png_error_count") == "0" && read("obj_error_count") == "0", "round 4 count");
            std::vector<std::string> produced;
            for (int i = 0; i < 3; ++i) produced.push_back(read("png_round4_path_" + std::to_string(i)));
            require(produced == std::vector<std::string>{"Images/A/Rgb.tex", retained.output, "Images/A/Test4.tex"},
                "unexpected residual paths");

            require(classify(&texture, texBefore, true, produced) == Finding::Review, "texture evidence");
            require(classify(&mesh, meshBefore, true, produced) == Finding::Review, "mesh evidence");
            require(classify(nullptr, texBefore, true, produced) == Finding::Unknown, "manual file");
            require(classify(&texture, missingRoot, true, produced) == Finding::WrongRoot, "missing root");
            require(classify(&texture, otherRoot, true, produced) == Finding::WrongRoot, "changed root");
            require(classify(&texture, texBefore, false, produced) == Finding::Incomplete, "partial scan");
            require(classify(&texture, texBefore, true, {"images/A/test.tex"}) == Finding::Claimed, "name in use");
            require(classify(&edited, editedBefore, true, produced) == Finding::Edited, "same-size edit");
            require(classify(&replaced, replacedBefore, true, produced) == Finding::Replaced, "same-byte replacement");
            require(classify(&retained, retainedBefore, true, produced) == Finding::SourceExists, "live input");
        };
        // The pipeline borrows importer pointers for its lifetime. Disarm the
        // one-shot callback on every exit before any captured locals disappear.
        static BeforeWriteback observer;
        bool inspected = false;
        {
            struct Disarm { BeforeWriteback& observer; ~Disarm() { observer.inspect = {}; } } disarm{observer};
            observer.inspect = [&] {
                require(!inspected && contents(root / edited.output) == altered, "expected pre-writeback bytes");
                require(fs::equivalent(source, observer.GetScanSourceDirectory()) &&
                        fs::equivalent(root, observer.GetScanDestDirectory()), "wrong effective root");
                verifyClaims();
                inspected = true;
            };
            ctx.pImportingSystem->AddImporter(&observer);
            ctx.pImportingSystem->ScanSourceDirectory(source.generic_string());
        }
        require(inspected, "missed pre-writeback audit");
        reportRound("report-round-4");
        verifyClaims();
        CA_LOG("[source-retirement] round4 png=3 obj=0 review=2 protected=8");

        auto stillRegistered = [&](History const& entry) {
            return registry.HasResource(entry.output)
                && registry.GetResource(entry.output).get() == entry.owner.get();
        };
        require(stillRegistered(texture) && stillRegistered(mesh)
            && contents(root / texture.output) == texture.bytes && contents(root / mesh.output) == mesh.bytes,
            "stale registration or file behavior changed");
        require(contents(root / edited.output) == edited.bytes && editedBefore.bytes == altered,
            "external edit writeback behavior changed");
        require(registry.GetResource(replaced.output).get() == retained.owner.get()
            && contents(root / retained.output) == retained.bytes && registry.HasResource(retained.output),
            "manual replacement or live control");
        CA_LOG("[source-retirement] stale texture+mesh registered=1 on_disk=1 external_edit_overwritten=1");

        // Independent experiments on fixture paths, not a cleanup operation.
        fs::rename(root / texture.output, held / "texture.bin");
        require(registry.ReleaseResource(mesh.output), "release mesh");
        registry.SerializeAll();
        require(stillRegistered(texture) && contents(root / texture.output) == texture.bytes,
            "missing file not restored");
        require(!registry.HasResource(mesh.output) && contents(root / mesh.output) == mesh.bytes,
            "release alone changed the file");
        CA_LOG("[source-retirement] disk_only recreated=1 release_only disk_remains=1");

        fs::rename(root / mesh.output, held / "mesh.bin");
        ctx.pImportingSystem->ScanSourceDirectory(source.generic_string());
        require(read("png_round5_count") == "3" && read("obj_round5_count") == "0"
            && !registry.HasResource(mesh.output) && !fs::exists(root / mesh.output)
            && stillRegistered(texture) && contents(root / texture.output) == texture.bytes,
            "missing file and registration after rescan");
        for (auto const* entry : {&texture, &edited, &replaced, &mesh})
            fs::rename(held / fs::path(entry->source).filename(), source / entry->source);
        ctx.pImportingSystem->ScanSourceDirectory(source.generic_string());
        require(read("png_round6_count") == "6" && read("obj_round6_count") == "1", "reimport count");
        for (auto const* entry : {&texture, &edited, &replaced, &retained, &mesh})
            require(registry.HasResource(entry->output) && !stillRegistered(*entry)
                && contents(root / entry->output) == entry->bytes, "reimport: " + entry->output);
        CA_LOG("[source-retirement] both_absent mesh_recreated=0 restored png=6 obj=1");
    }
}
