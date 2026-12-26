#pragma once
#include "D3DBufferObject.h"
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace graphics_backend
{
	// One owner per device generation. Creation, sealing and snapshots run
	// under the submission gate. Final releases may run on any thread.
	class PersistentBufferPool final : public std::enable_shared_from_this<PersistentBufferPool>
	{
	public:
		explicit PersistentBufferPool(uint64_t generation);
		~PersistentBufferPool();
		bool Enabled() const noexcept { return m_Enabled && !m_Sealed; }
		struct Attempt
		{
			char const* reason = "invalid";
			char const* stage = "validation";
		};
		castl::shared_ptr<D3DBufferObject> TryCreate(RenderBackend_D3D12& app,
			GPUBufferDescriptor desc, EBufferUsageFlags usage, Attempt& attempt);
		void Seal();
		void Capture(gpu_memory::Snapshot& snapshot) const;
#ifdef CA_SHADER_LIFETIME_PROBES
		void BeforeNativeAllocation(uint64_t request, bool shared);
		void Failed(uint64_t request, Attempt const& attempt, long long elapsed);
		uint64_t Begin(GPUBufferDescriptor desc, EBufferUsageFlags usage);
		void Observe(uint64_t request, D3DBufferObject const& object, EBufferUsageFlags usage,
			char const* reason, long long elapsed);
#endif
	private:
		struct Page;
		struct Lease;
		void Return(Lease& lease) noexcept;
		uint64_t const m_Generation;
		bool m_Enabled = true;
		bool m_Sealed = false;
		mutable std::mutex m_Mutex;
		// Only the exact read-only transfer usage below is admitted.
		std::unordered_map<uint64_t, std::vector<std::unique_ptr<Page>>> m_Classes;
#ifdef CA_SHADER_LIFETIME_PROBES
		uint64_t m_Request = 0;
		uint64_t m_Group = 0;
		bool m_FailGrowth = false;
		bool m_FailPage = false, m_FailDedicated = false;
		FILE* m_Audit = nullptr;
#endif
	};
}
