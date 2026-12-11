#pragma once
#include <filesystem>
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

	// Native host configuration. Mounted libraries live until the device is destroyed.
	class IShaderLibraryMounts
	{
	public:
		virtual ~IShaderLibraryMounts() = default;
		virtual ShaderMountResult MountShaderLibrary(std::string const& name, std::filesystem::path const& file,
			std::filesystem::path const& manifest) = 0;
		virtual std::string ProjectImportError() const = 0;
	};

	inline std::filesystem::path ShaderManifestPath(std::filesystem::path const& file)
	{
		auto root = file.parent_path();
		return root.parent_path() / (root.filename().string() + ".shader-manifests") /
			(file.filename().string() + ".manifest");
	}
}
