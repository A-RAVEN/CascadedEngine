#pragma once
#include <filesystem>
#include <memory>
#include <shared_mutex>
#include <map>
#include <set>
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
	// Immutable, instance-scoped program selection. Neither the device nor
	// a backend's library type crosses the host contract.
	class ShaderLibraryGeneration;
	using ShaderLibraryVersion = std::shared_ptr<ShaderLibraryGeneration const>;

	// A recording context observes publications without owning a backend or
	// pinning unrelated libraries for the lifetime of a recorded graph.
	class ShaderLibrarySelection final
	{
		template<class> friend class ShaderLibraryMounts;
		mutable std::shared_mutex mutex_;
		std::map<std::string, ShaderLibraryVersion> libraries_;
	public:
		ShaderLibraryVersion Find(std::string const& name) const
		{
			std::shared_lock lock(mutex_);
			auto it = libraries_.find(name);
			return it == libraries_.end() ? nullptr : it->second;
		}
	};
	using ShaderRecordingContext = std::weak_ptr<ShaderLibrarySelection const>;

	class ShaderLibraryGeneration final
	{
		template<class> friend class ShaderLibraryMounts;
		std::shared_ptr<void const> owner_, state_;
		ShaderRecordingContext context_;
		using Requirements = std::map<std::string, std::set<std::string, std::less<>>>;
		Requirements requirements_;
		ShaderLibraryGeneration(ShaderRecordingContext context, std::shared_ptr<void const> owner, std::shared_ptr<void const> state,
			std::string library, std::string hash, uint64_t generation, Requirements requirements)
			: owner_(std::move(owner)), state_(std::move(state)), context_(std::move(context)),
			  requirements_(std::move(requirements)), name(std::move(library)),
			  digest(std::move(hash)), id(generation) {}
	public:
		ShaderLibraryGeneration(ShaderLibraryGeneration const&) = delete;
		ShaderLibraryGeneration& operator=(ShaderLibraryGeneration const&) = delete;
		std::string const name, digest;
		uint64_t const id;
		bool BelongsTo(ShaderRecordingContext const& source) const
		{
			return !context_.owner_before(source) && !source.owner_before(context_);
		}
		bool UsesBlock(std::string const& module, std::string_view block) const
		{
			auto it = requirements_.find(module);
			return it != requirements_.end() && it->second.contains(block);
		}
		bool Current() const
		{
			auto source = context_.lock();
			return source && source->Find(name).get() == this;
		}
	};
	struct ShaderLayoutRef
	{
		std::string library, module;
		std::shared_ptr<ShaderCompilerSlang::target_layout::Layout const> layout;
		uint64_t node = ShaderCompilerSlang::target_layout::missing;
		ShaderLibraryVersion generation;
		explicit operator bool() const { return layout && node < layout->nodes.size(); }
		auto const& Root() const { return layout->nodes.at(node); }
	};

	// Legacy metadata queries stay valid for the lifetime of the backend.
	class IShaderLibraryMounts
	{
	public:
		virtual ~IShaderLibraryMounts() = default;
		virtual ShaderRecordingContext RecordingContext() const = 0;
		virtual ShaderLibraryVersion AcquireShaderLibrary(std::string const& name) const = 0;
		virtual bool OwnsShaderLibrary(ShaderLibraryVersion const& version) const = 0;
		virtual ShaderMountResult ReplaceShaderLibrary(std::string const& name, ShaderLibraryVersion const& expected,
			std::filesystem::path const& file, std::filesystem::path const& manifest) = 0;
		virtual ShaderLayoutRef ResolveShaderLayoutAt(ShaderLibraryVersion const& version,
			std::string const& type, std::string const& module = {}, std::string const& path = {}) const = 0;
		virtual ShaderCompilerSlang::target_layout::Layout const* FindTargetLayoutAt(
			ShaderLibraryVersion const& version, std::string const& module) const = 0;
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
