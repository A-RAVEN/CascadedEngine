namespace
{
	// Registered only during the live panel test. Read the source while borrowed,
	// then independently read the real texture used by the panel via the public API.
	class VerifyPanelFrames final : public cef_webview::ICefFrameRecorder
	{
	public:
		explicit VerifyPanelFrames(TestContext& ctx)
		    : modules(ctx.pModuleManager), backend(ctx.pGPUBackend), gate(EnvTextA("CASCADED_CEF_GATE"))
		{
			modules->AddInstance<cef_webview::ICefFrameRecorder>(CANAME("FrameRecorder"), this);
		}
		~VerifyPanelFrames()
		{
			modules->RemoveInstance<cef_webview::ICefFrameRecorder>(CANAME("FrameRecorder"));
		}

		bool Record(int callback, GPUGraph& graph, ExternalTextureBorrow const& borrow,
		            ExternalTextureSource const& source, ImageHandle const& target, std::string& error) override
		{
			if (gate == "fail-resize" && callback > 1 && !resizePreserved)
			{
				auto* panel = modules->GetInstance<cef_webview::ICefPanel>(CANAME("CefPanel"));
				if (!panel || !panel->FrameCount()) return false;
				auto last = panel->LatestTexture();
				if (previous)
				{
					resizePreserved = last == previous && panel->TextureWidth() == oldWidth &&
						panel->TextureHeight() == oldHeight && panel->FrameCount() == oldCount &&
						panel->TextureAdapterVendorId() == oldVendor && panel->TextureAdapterDeviceId() == oldDevice &&
						previous->GetDescriptor().width == static_cast<uint32_t>(oldWidth);
					if (!resizePreserved) return false;
					CA_LOG("CEF resize failure preserved previous texture and descriptor");
				}
				else if (last && last->GetDescriptor() != target.GetExternalManagedTexture()->GetDescriptor())
				{
					previous = last;
					oldWidth = panel->TextureWidth();
					oldHeight = panel->TextureHeight();
					oldCount = panel->FrameCount();
					oldVendor = panel->TextureAdapterVendorId();
					oldDevice = panel->TextureAdapterDeviceId();
					// Deliberately mismatch the old destination and new source. Validation
					// must reject this before any GPU writes or publication can occur.
					CopyExternalTexture(graph, borrow, ImageHandle(previous));
					return true;
				}
			}
			if (callback == 45 && gate == "fail-frame")
			{
				error = "E_CEF_INJECTED_COPY";
				consecutive = 0;
				return false;
			}
			if (callback == 45 && gate == "stale-frame") omit = true;
			row = castl::make_shared<TextureRegionReadback>();
			row->width = source.width;
			row->y = (source.height + 9u) / 18u;
			row->bytes.resize(size_t(source.width) * 4);
			// The negative control still submits work and obtains a real completion.
			CopyExternalTexture(graph, borrow, omit ? ImageHandle{} : target, row);
			return true;
		}

		bool Verify(ImageHandle const& target, std::string& error) override
		{
			auto const& desc = target.GetExternalManagedTexture()->GetDescriptor();
			if (!row || !row->ready || row->width != desc.width || row->y >= desc.height)
			{
				error = "E_CEF_SOURCE_READBACK";
				consecutive = 0;
				return false;
			}
			pixels.resize(size_t(desc.width) * desc.height * 4);
			auto token = backend->Readback(target, pixels);
			if (!token)
			{
				error = "E_CEF_TARGET_READBACK";
				consecutive = 0;
				return false;
			}
			token->Wait();
			auto const* actual = pixels.data() + size_t(row->y) * desc.width * 4;
			if (std::memcmp(row->bytes.data(), actual, row->bytes.size()) != 0)
			{
				error = "E_CEF_STALE_FRAME: source and target barcode rows differ";
				omit = false;
				consecutive = 0;
				return false;
			}
			if (++consecutive == 120) CA_LOG("CEF verified 120 consecutive source/target rows");
			return true;
		}

		bool ResizePreserved() const { return resizePreserved; }

	private:
		castl::shared_ptr<GPUTexture> previous;
		int oldWidth{}, oldHeight{}, oldCount{};
		uint32_t oldVendor{}, oldDevice{};
		bool resizePreserved{};
		cacore::IModuleManager* modules;
		CRenderBackend* backend;
		std::string gate;
		castl::shared_ptr<TextureRegionReadback> row;
		std::vector<uint8_t> pixels;
		int consecutive{};
		bool omit{};
	};
}
