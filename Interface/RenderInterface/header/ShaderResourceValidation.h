#pragma once
#include <cstdint>

namespace ShaderCompilerSlang::target_layout { struct Node; }

namespace graphics_backend
{
	class GPUGraph;
	class BufferHandle;
	class ImageHandle;
	struct GPUTextureView;
	struct ShaderLayoutRef;

	// With no graph the allocation of a named handle may still be pending.
	void ValidateShaderBuffer(void const* owner, ShaderCompilerSlang::target_layout::Node const& field,
		BufferHandle const& buffer, GPUGraph const* graph);
	void ValidateShaderBuffer(void const* owner, ShaderLayoutRef const& layout, uint64_t node,
		BufferHandle const& buffer, GPUGraph const* graph);
	void ValidateShaderImage(void const* owner, ShaderCompilerSlang::target_layout::Node const& field,
		ImageHandle const& image, GPUTextureView const& view, GPUGraph const* graph,
		bool supportsVolumeViews, bool supportsSlicedVolumeUAVViews = true);
}
