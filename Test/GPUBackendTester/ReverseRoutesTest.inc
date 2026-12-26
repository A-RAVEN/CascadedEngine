namespace
{
    void CheckRoute(bool ok, char const* operation)
    {
        if (!ok) throw std::runtime_error(operation);
    }

    void PrimeRouteError(cs_script::IScriptHost& host)
    {
        CheckRoute(!hostTables.Measure(&host, 9998u) &&
                   std::string(host.LastError()).starts_with("未知接口编号 9998："), "prime error");
        CA_LOG("[routes] baseline {}", host.LastError());
    }

    template<class Interface, class Table>
    struct ObservedRoute
    {
        cs_script::IScriptHost& host;
        uint32_t id;
        Table api;

        ObservedRoute(cs_script::IScriptHost& owner, uint32_t number) : host(owner), id(number)
        {
            std::vector<unsigned char> storage;
            auto table = hostTables.Fetch<Table>(&host, id, storage);
            CheckRoute(table && table->ResolveImpl && table->ReleaseImpl && table->ReverseKeepAliveCount, "table");
            api = *table;
        }

        Interface* Live(uint64_t handle) const
        {
            CheckRoute(handle && api.ReverseKeepAliveCount(handle) == 1, "initial keepalive");
            PrimeRouteError(host);
            std::string const before = host.LastError();
            auto object = host.ResolveReverseInterface(id, handle);
            CheckRoute(host.LastError() == before, "success replaced error");
            CheckRoute(object && object == api.ResolveImpl(handle) && api.ReverseKeepAliveCount(handle) == 1,
                       "identity");
            CA_LOG("[routes] live interface={} handle={}", id, handle);
            return static_cast<Interface*>(object);
        }

        void Rejected(uint64_t handle) const
        {
            CheckRoute(!api.ResolveImpl(handle), "wrong handle accepted by table");
            PrimeRouteError(host);
            CheckRoute(!host.ResolveReverseInterface(id, handle), "wrong handle accepted");
            std::string detail = host.LastError();
            CheckRoute(detail == "ResolveReverseInterface：句柄 " + std::to_string(handle) +
                       " 解析不到实现（接口编号 " + std::to_string(id) + "）", "stale diagnostic");
            CA_LOG("[routes] rejected {}", detail);
        }

        void Retired(uint64_t handle) const
        {
            Rejected(handle);
            CheckRoute(api.ReverseKeepAliveCount(handle) == 0 && api.ReleaseImpl(handle) == 1001, "retirement");
        }

        void Release(uint64_t handle) const
        {
            CheckRoute(api.ReleaseImpl(handle) == 0, "release");
            Retired(handle);
        }
    };
}

void TestReverseRoutes(TestContext& ctx)
{
    using namespace resource_management;
    auto host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    auto registry = ctx.pResourceManagingSystem;
    CheckRoute(host && registry && hostTables.Connected(host), "host");
    auto path = cacore::CascadedTemp::Root() / "reverse-routes.txt";
    std::filesystem::remove(path);
    struct Environment
    {
        ~Environment()
        {
            for (auto name : {"CASCADED_CSHARP_RESOURCE_PHASE", "CASCADED_CSHARP_RESOURCE_PROBE",
                              "CASCADED_CSHARP_RESOURCE_READINGS"})
                ::SetEnvironmentVariableA(name, nullptr);
        }
    } env;
    ::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PROBE", "1");
    ::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_READINGS", path.string().c_str());
    auto tick = [&](char const* phase) {
        std::string before = host->LastError();
        ::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PHASE", phase);
        auto value = host->Tick(0.016);
        CheckRoute(value > 0 && host->LastError() == before && ReadProbeValue(path, "probe_error").empty(), phase);
    };
    auto read = [&](char const* key) { return std::stoull(ReadProbeValue(path, key)); };
    ObservedRoute<IResourceFactory, resource_management__IResourceFactoryApi_v2>
        factories(*host, kBindingInterfaceIdresource_management__IResourceFactory);
    ObservedRoute<IResource, resource_management__IResourceApi_v2>
        resources(*host, kBindingInterfaceIdresource_management__IResource);
    ObservedRoute<ResourceImporter, resource_management__ResourceImporterApi_v2>
        importers(*host, kBindingInterfaceIdresource_management__ResourceImporter);
    ObservedRoute<ResourceImporterProductions, resource_management__ResourceImporterProductionsApi_v2>
        products(*host, kBindingInterfaceIdresource_management__ResourceImporterProductions);
    ObservedRoute<imgui_display::IImGuiUI, imgui_display__IImGuiUIApi_v2>
        ui(*host, kBindingInterfaceIdimgui_display__IImGuiUI);
    ObservedRoute<cef_webview::ICefPanelCallback, cef_webview__ICefPanelCallbackApi_v2>
        panels(*host, kBindingInterfaceIdcef_webview__ICefPanelCallback);

    tick("create-factory");
    tick("route-start");
    auto factory = read("factory_handle"), panel = read("panel"), replacement = read("replacement");
    auto* original = factories.Live(factory);
    auto* events = panels.Live(panel);
    CheckRoute(original->GetResourceType() == "CSharpProbe", "managed factory");
    events->OnFrameReady(73);
    events->OnLoadEnd(202);
    events->OnConsoleMessage();
    CheckRoute(read("first_frame") == 73 && read("first_load") == 202 && read("first_console") == 1, "panel events");
    ui.Live(read("ui"))->OnFrame();
    CheckRoute(read("ui_frame") == 1, "UI event");
    CheckRoute(importers.Live(read("importer"))->GetTags() == "CSharp;Probe", "importer tags");
    auto* iterator = products.Live(read("products"));
    CheckRoute(iterator->HasNext() && iterator->NextPath() == "CSharpProbe/Imported_A.res", "product path");

    registry->RegisterFactory("CSharpProbe", factory, original, factories.api.ReleaseImpl);
    const std::string key = "Routes/first.res";
    auto resource = registry->CreateResource("CSharpProbe", key);
    tick("after-create");
    auto borrowed = read("resource_handle");
    CheckRoute(resource && resources.Live(borrowed) == resource.get() && read("create_count") == 1, "borrow");
    ReverseRecordingBatch bytes;
    resources.Live(borrowed)->Serialize(&bytes);
    CheckRoute(bytes.Submits == 1 && bytes.Bytes == std::vector<unsigned char>{0xde, 0xad, 0xbe, 0xef}, "bytes");

    factories.Rejected(panel);
    panels.Rejected(factory);
    resources.Rejected(0);
    for (auto id : {kBindingInterfaceIdgraphics_backend__GPUBuffer, kBindingInterfaceIdcef_webview__ICefPanel,
                    kBindingInterfaceIdimgui_display__IImGui, 9999u})
    {
        PrimeRouteError(*host);
        CheckRoute(!host->ResolveReverseInterface(id, panel), "forward or unknown");
        std::string detail = host->LastError();
        CheckRoute(detail == "ResolveReverseInterface：接口编号 " + std::to_string(id) + " 没有反向登记表", "wrong route");
        CA_LOG("[routes] rejected {}", detail);
    }
    CheckRoute(hostTables.Measure(host, 9999u) == 0 &&
               std::string(host->LastError()).find("未知接口编号 9999") != std::string::npos, "unknown table");

    panels.Release(panel);
    tick("route-reuse");
    auto next = read("next");
    CheckRoute(next != panel && (next & cascaded_bindings::kHandleIndexMask) ==
               (panel & cascaded_bindings::kHandleIndexMask), "slot generation");
    panels.Retired(panel);
    panels.Live(next)->OnFrameReady(114);
    CheckRoute(read("first_frame") == 73 && read("second_frame") == 114, "wrong generation");
    auto* other = factories.Live(replacement);
    CheckRoute(other != original, "distinct proxies");
    registry->RegisterFactory("CSharpProbe", replacement, other, factories.api.ReleaseImpl);
    factories.Retired(factory);
    CheckRoute(factories.Live(replacement) == registry->GetFactory("CSharpProbe") &&
               other->GetResourceType() == "CSharpProbe", "replacement");

    tick("dispose-resource");
    CheckRoute(read("dispose_code") == 0 && read("dispose_again_code") == 1001, "managed release");
    resources.Rejected(borrowed);
    CheckRoute(registry->GetResource(key).get() == resource.get() && resources.api.ReverseKeepAliveCount(borrowed) == 1,
               "registry owner");
    resource.reset();
    CheckRoute(registry->ReleaseResource(key), "drop resource");
    resources.Retired(borrowed);
    CheckRoute(registry->UnregisterFactory("CSharpProbe"), "drop factory");
    factories.Retired(replacement);
    panels.Release(next);
    products.Release(read("products"));
    importers.Release(read("importer"));
    ui.Release(read("ui"));
    CA_LOG("[routes] callbacks, bytes, replacement, borrowed lifetime and reused slot verified");
}
