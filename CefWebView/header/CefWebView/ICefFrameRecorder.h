#pragma once
#include <string>

namespace graphics_backend
{
	class GPUGraph;
	class ExternalTextureBorrow;
	class ImageHandle;
	struct ExternalTextureSource;
}

namespace cef_webview
{
	// Optional native host instrumentation. Looked up for the duration of one
	// paint only. The panel retains submission, lifetime and publication control.
	struct ICefFrameRecorder
	{
		virtual bool Record(int callback, graphics_backend::GPUGraph& graph,
		                    graphics_backend::ExternalTextureBorrow const& borrow,
		                    graphics_backend::ExternalTextureSource const& source,
		                    graphics_backend::ImageHandle const& target, std::string& error) = 0;
		virtual bool Verify(graphics_backend::ImageHandle const& target, std::string& error) = 0;
	protected:
		~ICefFrameRecorder() = default;
	};
}
