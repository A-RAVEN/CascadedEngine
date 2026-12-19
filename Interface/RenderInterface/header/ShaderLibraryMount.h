#pragma once
#include <filesystem>
#include <memory>
#include <CASTL/CASharedPtr.h>
#include <ShaderTargetLayout.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace graphics_backend
{
	struct ShaderReference
	{
		std::string library;
		std::string entry;

		static ShaderReference Parse(std::string_view text)
		{
			const auto split = text.find("::");
			if (text.empty() || split == 0 || (split != text.npos &&
				(split + 2 == text.size() || text.find("::", split + 2) != text.npos)))
				return {}; // Invalid references miss the lookup, including calls from the generated C ABI.
			if (split == text.npos)
				return { "Project", std::string(text) };
			return { std::string(text.substr(0, split)), std::string(text.substr(split + 2)) };
		}

		std::string Qualify(std::string_view name) const
		{
			return library + "::" + std::string(name);
		}
	};

	struct ShaderMountResult
	{
		std::string digest;
		std::string error;
		explicit operator bool() const { return error.empty(); }
	};

	class ShaderStruct;
	struct ShaderLibraryGeneration final {};
	struct ShaderLayoutRef
	{
		std::string library, module;
		std::shared_ptr<ShaderCompilerSlang::target_layout::Layout const> layout;
		uint64_t node = ShaderCompilerSlang::target_layout::missing;
		std::shared_ptr<ShaderLibraryGeneration const> generation;
		explicit operator bool() const { return layout && node < layout->nodes.size(); }
		auto const& Root() const { return layout->nodes.at(node); }
	};

	// Native host configuration. Mounted libraries live until the device is destroyed.
	class IShaderLibraryMounts
	{
	public:
		virtual ~IShaderLibraryMounts() = default;
		virtual ShaderLayoutRef ResolveShaderLayout(std::string const& library, std::string const& type,
			std::string const& module = {}, std::string const& path = {}) const = 0;
		virtual castl::shared_ptr<ShaderStruct> CreateShaderStructAt(ShaderLayoutRef const& layout) = 0;
		virtual bool IsCurrent(ShaderLayoutRef const& layout) const = 0;
		virtual ShaderMountResult MountShaderLibrary(std::string const& name, std::filesystem::path const& file,
			std::filesystem::path const& manifest) = 0;
		// Missing on historical libraries. The module is relative to the content root with .slang extension.
		virtual ShaderCompilerSlang::target_layout::Layout const* FindTargetLayout(
			std::string const& library, std::string const& module) const = 0;
		ShaderCompilerSlang::target_layout::Layout const& RequireTargetLayout(
			std::string const& library, std::string const& module) const
		{
			if (auto result = FindTargetLayout(library, module)) return *result;
			throw std::runtime_error(library + "::" + module + ": missing target layout. Reimport the shader library.");
		}
		virtual std::string ProjectImportError() const = 0;
	};

	inline std::filesystem::path ShaderManifestPath(std::filesystem::path const& file)
	{
		auto root = file.parent_path();
		return root.parent_path() / (root.filename().string() + ".shader-manifests") /
			(file.filename().string() + ".manifest");
	}
}
