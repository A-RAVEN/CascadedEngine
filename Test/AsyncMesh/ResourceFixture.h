#pragma once
#include <cstdint>

#ifdef ResourceFixture_EXPORTS
#define FIXTURE_API __declspec(dllexport)
#else
#define FIXTURE_API __declspec(dllimport)
#endif

// Test only. Each successful call returns an owned handle. Join borrows all
// three inputs and retains immutable payloads. Release once per handle.
// Errors: 1 texture read, 2 mesh decode, 3 material resolution, -1 unexpected.
extern "C"
{
    FIXTURE_API void* ResourceLoad(int branch, int fault, uint64_t* readNs, uint64_t* decodeNs, int* error) noexcept;
    FIXTURE_API void* ResourceJoin(void* mesh, void* texture, void* material, int* error) noexcept;
    // The owner selects 0, 2, or 4 resident textures before launching any work.
    // Pass -1 after all users have released their handles to return to the 3-part test.
    FIXTURE_API int ResourceConfigureTextures(int resident) noexcept;
    FIXTURE_API int ResourceCacheHits() noexcept;
    FIXTURE_API void* ResourceJoinMany(void* const* inputs, int count, int* error) noexcept;
    FIXTURE_API uint32_t ResourceDigest(void* bundle) noexcept;
    FIXTURE_API void ResourceRelease(void* handle) noexcept;
    FIXTURE_API int ResourceLive() noexcept;
    FIXTURE_API int ResourceParts() noexcept;
}
#undef FIXTURE_API
