#pragma once
#include "D3DBufferObject.h"
#include <memory>
#include <mutex>
#include <vector>

namespace graphics_backend
{
	// One compatibility class per device generation. Growth and snapshots are
	// called under the submission gate. Final releases may run on any thread.
	class PersistentBufferPool final : public std::enable_shared_from_this<PersistentBufferPool>
	{
	public:
		explicit PersistentBufferPool(uint64_t generation);
		~PersistentBufferPool();
		bool Enabled() const noexcept { return m_Enabled && !m_Sealed; }
		static bool Eligible(GPUBufferDescriptor desc, EBufferUsageFlags usage);
		castl::shared_ptr<D3DBufferObject> TryCreate(RenderBackend_D3D12& app);
		void Seal();
		void Capture(gpu_memory::Snapshot& snapshot) const;
#ifdef CA_SHADER_LIFETIME_PROBES
		void Observe(D3DBufferObject const& object, EBufferUsageFlags usage);
#endif
	private:
		struct Page;
		struct Lease;
		void Return(Lease& lease) noexcept;
		static constexpr uint64_t Capacity = 64 * 1024;
		static constexpr uint64_t Stride = 80;
		static constexpr uint64_t Slots = Capacity / Stride;
		uint64_t const m_Generation;
		bool m_Enabled = true;
		bool m_Sealed = false;
		mutable std::mutex m_Mutex;
		std::vector<std::unique_ptr<Page>> m_Pages;
#ifdef CA_SHADER_LIFETIME_PROBES
		bool m_FailGrowth = false;
		FILE* m_Audit = nullptr;
#endif
	};
}
