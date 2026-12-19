#pragma once
#include <memory>

namespace graphics_backend
{
	// Only CRenderBackend can issue an identity, at resource creation. The weak
	// reference also rejects resources surviving a backend at a recycled address.
	template<class Flags>
	class GPUResourceOwnership
	{
	public:
		GPUResourceOwnership() = default;
		GPUResourceOwnership(GPUResourceOwnership const&) = delete;
		GPUResourceOwnership& operator=(GPUResourceOwnership const&) = delete;
		bool IsOwnedBy(void const* backend) const { return backend && owner_.lock().get() == backend; }
		Flags Usage() const { return usage_; }
	private:
		friend class CRenderBackend;
		std::weak_ptr<void const> owner_;
		Flags usage_{};
	};
}
