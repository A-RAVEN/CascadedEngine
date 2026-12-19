#pragma once

namespace ShaderCompilerSlang::target_layout { struct Node; }

namespace graphics_backend
{
	class GPUGraph;
	class BufferHandle;
	class ImageHandle;
	struct GPUTextureView;

	// With no graph the allocation of a named handle may still be pending.
	void ValidateShaderBuffer(void const* owner, ShaderCompilerSlang::target_layout::Node const& field,
		BufferHandle const& buffer, GPUGraph const* graph);
	void ValidateShaderImage(void const* owner, ShaderCompilerSlang::target_layout::Node const& field,
		ImageHandle const& image, GPUTextureView const& view, GPUGraph const* graph);
}
