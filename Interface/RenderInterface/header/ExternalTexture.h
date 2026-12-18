#pragma once
#include "Common.h"
#include <CASTL/CASharedPtr.h>
#include <CASTL/CAVector.h>
#include <thread>

namespace graphics_backend
{
	enum class ExternalTextureHandleKind : uint8_t { D3D11TextureNT };

	struct ExternalTextureCapabilities
	{
		bool supported{};
		uint32_t vendorId{};
		uint32_t deviceId{};
		uint64_t adapterLuid{};
	};

	// The producer must finish its writes before the borrow begins. Neither the
	// graph nor the backend takes ownership of the producer's native handle.
	struct ExternalTextureSource
	{
		ExternalTextureHandleKind kind{ExternalTextureHandleKind::D3D11TextureNT};
		uint64_t handle{};
		uint64_t adapterLuid{};
		uint32_t width{};
		uint32_t height{};
		ETextureFormat format{};
	};

	// Native, scope-bound input. A saved graph cannot prolong the lease, execute
	// it from another thread, or submit it twice, even through a graph snapshot.
	class ExternalTextureBorrow final
	{
	public:
		explicit ExternalTextureBorrow(ExternalTextureSource source)
		    : m_Source(source), m_State(castl::make_shared<State>()) {}
		ExternalTextureBorrow(ExternalTextureBorrow const&) = delete;
		ExternalTextureBorrow& operator=(ExternalTextureBorrow const&) = delete;

	private:
		friend struct ExternalTextureTransfer;
		struct State
		{
			std::thread::id const owner = std::this_thread::get_id();
			bool submitted = false;
		};
		ExternalTextureSource const m_Source;
		castl::shared_ptr<State> const m_State;
	};

	// Optional contiguous span of texels in the source. Only valid after a
	// successful synchronous submission. The region is measured in pixels.
	struct TextureRegionReadback
	{
		uint32_t x{};
		uint32_t y{};
		uint32_t width{};
		castl::vector<uint8_t> bytes;
		bool ready{};
	};
}
