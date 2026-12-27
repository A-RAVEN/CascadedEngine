#pragma once
#include <atomic>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <map>
#include <set>
#include <CASTL/CASharedPtr.h>
#include <ShaderTargetLayout.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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
		friend class ShaderLibraryBatch;
		using Libraries = std::map<std::string, ShaderLibraryVersion>;
		mutable std::shared_mutex mutex_;
		Libraries libraries_;
		// Shared by callers in different DLLs. Graph recording always reads
		// libraries_ directly, including on the initializing thread.
		std::map<std::thread::id, Libraries> previews_;

		ShaderLibraryVersion FindLocked(std::string const& name) const
		{
			auto it = libraries_.find(name);
			return it == libraries_.end() ? nullptr : it->second;
		}
		void CheckLocked(std::string const& name, ShaderLibraryVersion const& expected) const
		{
			auto active = FindLocked(name);
			if (active == expected) return;
			if (!expected) throw std::runtime_error(name + ": Duplicate library name");
			if (!active) throw std::runtime_error(name + ": Shader library not mounted");
			throw std::runtime_error(name + ": Stale or foreign expected shader version");
		}
		ShaderLibraryVersion Resolve(std::string const& name) const
		{
			std::shared_lock lock(mutex_);
			auto preview = previews_.find(std::this_thread::get_id());
			if (preview != previews_.end())
				if (auto it = preview->second.find(name); it != preview->second.end()) return it->second;
			return FindLocked(name);
		}
	public:
		ShaderLibraryVersion Find(std::string const& name) const
		{
			std::shared_lock lock(mutex_);
			return FindLocked(name);
		}
	};
	using ShaderRecordingContext = std::weak_ptr<ShaderLibrarySelection const>;

	class ShaderLibraryGeneration final
	{
		template<class> friend class ShaderLibraryMounts;
		friend class ShaderLibraryBatch;
		mutable std::atomic_bool published_{false};
		std::shared_ptr<void const> owner_, state_;
		ShaderRecordingContext context_;
		using Requirements = std::map<std::string, std::set<std::string, std::less<>>>;
		Requirements requirements_;
		ShaderLibraryGeneration(ShaderRecordingContext context, std::shared_ptr<void const> owner, std::shared_ptr<void const> state,
			std::string library, std::string hash, std::string format, uint64_t generation, Requirements requirements)
			: owner_(std::move(owner)), state_(std::move(state)), context_(std::move(context)),
			  requirements_(std::move(requirements)), name(std::move(library)),
			  digest(std::move(hash)), formatVersion(std::move(format)), id(generation) {}
	public:
		ShaderLibraryGeneration(ShaderLibraryGeneration const&) = delete;
		ShaderLibraryGeneration& operator=(ShaderLibraryGeneration const&) = delete;
		std::string const name, digest, formatVersion;
		uint64_t const id;
		// A retired version remains usable by its recorded graphs.
		bool WasPublished() const noexcept { return published_.load(); }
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
		friend class ShaderLibraryBatch;
		virtual std::shared_ptr<ShaderLibrarySelection> BatchSelection() = 0;
		virtual ShaderLibraryVersion PrepareShaderLibrary(std::string const& name,
			std::filesystem::path const& file, std::filesystem::path const& manifest) = 0;
	public:
		virtual ~IShaderLibraryMounts() = default;
		virtual std::string const& ShaderBackend() const = 0;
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
		// Returns the manifest format version ("shLib-v1".."shLib-v4") of the active library, or empty if unmounted.
		virtual std::string MountedLibraryFormatVersion(std::string const& library) const
		{
			auto version = AcquireShaderLibrary(library);
			return version ? version->formatVersion : std::string{};
		}
		static bool IsLegacyFormatVersion(std::string_view formatVersion) noexcept
		{
			return formatVersion == "shLib-v1" || formatVersion == "shLib-v2";
		}
		// Missing on historical libraries. The module is relative to the content root with .slang extension.
		virtual ShaderCompilerSlang::target_layout::Layout const* FindTargetLayout(
			std::string const& library, std::string const& module) const = 0;
		ShaderCompilerSlang::target_layout::Layout const& RequireTargetLayout(
			std::string const& library, std::string const& module) const
		{
			if (auto result = FindTargetLayout(library, module)) return *result;
			auto const formatVersion = MountedLibraryFormatVersion(library);
			if (IsLegacyFormatVersion(formatVersion))
				throw std::runtime_error(library + "::" + module + ": legacy shader library format " + formatVersion +
					" lacks target_layout (texture return types cannot be verified). Reimport shader sources to shLib-v4.");
			throw std::runtime_error(library + "::" + module + ": missing target layout. Reimport the shader library.");
		}
		virtual std::string ProjectImportError() const = 0;
	};

	// One transaction per initialization. The host must retain the backends
	// and finish (or destroy) the locked transaction on the locking thread.
	class ShaderLibraryBatch final
	{
		using Selection = ShaderLibrarySelection;
		struct Group
		{
			std::shared_ptr<Selection> owner;
			Selection::Libraries expected, candidates, staged;
			bool entered = false;
		};
		// Both readers and writers acquire each selection once, in this order.
		std::map<Selection const*, Group> groups_;
		std::vector<std::unique_lock<std::shared_mutex>> locks_;
		enum class Phase { Preparing, Entered, Locked, Finished } phase_ = Phase::Preparing;
		std::thread::id thread_;

		Group& Register(IShaderLibraryMounts& mounts, std::string const& name, ShaderLibraryVersion expected)
		{
			if (phase_ != Phase::Preparing) throw std::logic_error("Shader batch is closed for preparation");
			if (name.empty() || name.find("::") != name.npos) throw std::invalid_argument("Invalid library name");
			auto owner = mounts.BatchSelection();
			std::shared_lock lock(owner->mutex_);
			owner->CheckLocked(name, expected);
			auto& group = groups_[owner.get()];
			group.owner = std::move(owner);
			if (!group.expected.emplace(name, std::move(expected)).second)
				throw std::invalid_argument(name + ": duplicate shader batch entry");
			return group;
		}
		void Leave() noexcept
		{
			for (auto& [key, group] : groups_)
			{
				if (!group.entered) continue;
				std::unique_lock lock(group.owner->mutex_);
				group.owner->previews_.erase(thread_);
				group.entered = false;
			}
		}
		void Finish() noexcept
		{
			locks_.clear();
			Leave();
			groups_.clear();
			phase_ = Phase::Finished;
		}
	public:
		ShaderLibraryBatch() = default;
		ShaderLibraryBatch(ShaderLibraryBatch const&) = delete;
		ShaderLibraryBatch& operator=(ShaderLibraryBatch const&) = delete;
		~ShaderLibraryBatch() { Finish(); }

		// A null expectation requires an absent library. Expect alone fences
		// a dependency without changing its generation.
		void Expect(IShaderLibraryMounts& mounts, std::string const& name, ShaderLibraryVersion expected)
		{
			try { Register(mounts, name, std::move(expected)); }
			catch (...) { Finish(); throw; }
		}
		ShaderLibraryVersion Add(IShaderLibraryMounts& mounts, std::string const& name,
			ShaderLibraryVersion expected, std::filesystem::path const& file, std::filesystem::path const& manifest)
		{
			try
			{
				auto& group = Register(mounts, name, std::move(expected));
				auto candidate = mounts.PrepareShaderLibrary(name, file, manifest);
				group.candidates.emplace(name, candidate);
				return candidate;
			}
			catch (...) { Finish(); throw; }
		}
		void Enter()
		{
			try
			{
				if (phase_ != Phase::Preparing) throw std::logic_error("Invalid shader preview phase");
				thread_ = std::this_thread::get_id();
				for (auto& [key, group] : groups_)
				{
					// Reused generations are also fixed for initialization.
					// A racing writer invalidates Lock, never the preview.
					auto preview = group.expected;
					for (auto const& [name, candidate] : group.candidates) preview.at(name) = candidate;
					std::unique_lock lock(group.owner->mutex_);
					if (!group.owner->previews_.emplace(thread_, std::move(preview)).second)
						throw std::logic_error("Nested shader preview on the same backend");
					group.entered = true;
				}
				phase_ = Phase::Entered;
			}
			catch (...) { Finish(); throw; }
		}
		// Leave the preview before taking any publication lock. Do not query
		// participating backends again until Commit or destruction.
		void Lock()
		{
			try
			{
				if (phase_ != Phase::Preparing && phase_ != Phase::Entered)
					throw std::logic_error("Invalid shader publication phase");
				Leave();
				locks_.reserve(groups_.size());
				for (auto& [key, group] : groups_) locks_.emplace_back(group.owner->mutex_);
				for (auto& [key, group] : groups_)
				{
					for (auto const& [name, expected] : group.expected) group.owner->CheckLocked(name, expected);
					if (group.candidates.empty()) continue;
					// Preserve other libraries published since preparation.
					group.staged = group.owner->libraries_;
					for (auto const& [name, candidate] : group.candidates)
						group.staged.insert_or_assign(name, candidate);
				}
				phase_ = Phase::Locked;
			}
			catch (...) { Finish(); throw; }
		}
		void Commit() noexcept
		{
			if (phase_ != Phase::Locked) std::terminate();
			for (auto& [key, group] : groups_)
				if (!group.candidates.empty()) group.owner->libraries_.swap(group.staged);
			for (auto const& [key, group] : groups_)
				for (auto const& [name, candidate] : group.candidates) candidate->published_.store(true);
			Finish();
		}

		struct Request { IShaderLibraryMounts const& mounts; std::string name; };
		// Return committed versions in request order under one read boundary.
		static std::vector<ShaderLibraryVersion> Snapshot(std::initializer_list<Request> requests)
		{
			std::vector<std::shared_ptr<Selection const>> owners;
			std::map<Selection const*, std::shared_lock<std::shared_mutex>> locks;
			for (auto const& request : requests)
			{
				auto owner = request.mounts.RecordingContext().lock();
				if (!owner) throw std::runtime_error("Expired shader backend");
				locks.try_emplace(owner.get());
				owners.emplace_back(std::move(owner));
			}
			for (auto& [owner, lock] : locks) lock = std::shared_lock(owner->mutex_);
			std::vector<ShaderLibraryVersion> result;
			result.reserve(requests.size());
			for (auto const& request : requests)
				result.push_back(owners[result.size()]->FindLocked(request.name));
			return result;
		}
	};

	inline std::filesystem::path ShaderManifestPath(std::filesystem::path const& file)
	{
		auto root = file.parent_path();
		return root.parent_path() / (root.filename().string() + ".shader-manifests") /
			(file.filename().string() + ".manifest");
	}
}
