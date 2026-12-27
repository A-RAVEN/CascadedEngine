#pragma once
#include "ShaderLibraryMount.h"
#include "ShaderEntryWire.h"
#include "Common.h"
#include "ShaderStageName.h"
#include <ShaderLayoutContract.h>
#include <Compiler.h>
#include <CACore/CAHash.h>
#include <CodeGenSerialization.h>
#include <cstdint>
#include <fstream>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

namespace graphics_backend
{
	namespace shader_library_detail
	{
		namespace tl = ShaderCompilerSlang::target_layout;

		// The public block type, not the file name or binding slot, identifies
		// a declaration shared by multiple modules in this library.
		class Declarations
		{
			struct Record
			{
				tl::Contract contract;
				std::string module;
			};
			std::map<std::string, Record> names_;
		public:
			template<class Table>
			void Check(std::string const& module, tl::Layout const& layout, Table const& published)
			{
				tl::Validate(layout, module);
				std::set<std::string> required;
				for (auto const& [name, data] : published)
					if (std::string_view(name.c_str()) != "__Root") required.emplace(name.c_str());
				std::set<std::string> found;
				for (size_t i = 0; i < layout.nodes.size(); ++i)
				{
					auto const& n = layout.nodes[i];
					// ReflectTypeLayouts publishes nested by-value structs as well as blocks.
					if (n.kind != "struct" || !required.contains(n.typeName) || n.path.starts_with("entries.") ||
						n.path.find("[record]") != std::string::npos) continue;
					found.emplace(n.typeName);
					auto contract = tl::Describe(layout, i);
					auto it = names_.find(n.typeName);
					if (it == names_.end())
						names_.emplace(n.typeName, Record{std::move(contract), module});
					else if (it->second.contract.logical != contract.logical)
						throw std::runtime_error(module + ": " + n.path + ": layout conflict for " +
							n.typeName + " with " + it->second.module);
				}
				for (auto const& name : required)
					if (!found.contains(name)) throw std::runtime_error(module + ": missing public layout " + name);
			}
		};

		// A zero key preserves the legacy lookup but cannot prove compatibility.
		// Track known keys independently so an unknown variant cannot mask a conflict.
		class LayoutMerge
		{
		public:
			template<class Map>
			bool Add(Map& table, typename Map::key_type const& name, typename Map::mapped_type const& data,
				std::string_view shader, bool verifiedDeclaration = false)
			{
				const auto key = data.m_ParameterLayoutKey;
				if (key != 0)
				{
					const auto* lookupName = name.c_str();
					if (!lookupName || !*lookupName)
						throw std::runtime_error(std::string(shader) + ": keyed shader layout has no name");
					auto [where, added] = known_.try_emplace(lookupName, key, shader, verifiedDeclaration);
					if (!added && where->second.key != key)
					{
						// Only a fully compared v3 declaration allows physical variants.
						// Do not advertise the first variant's legacy key for the whole name.
						if (verifiedDeclaration && where->second.verified)
						{
							table.at(name).m_ParameterLayoutKey = 0;
							return false;
						}
						const auto* typeName = data.m_TypeName.c_str();
						throw std::runtime_error(std::string(shader) + ": layout conflict for " +
							(typeName && *typeName ? typeName : lookupName) +
							" (layout key " + std::to_string(key) + " differs from " + where->second.shader +
							" with key " + std::to_string(where->second.key) + ")");
					}
				}
				auto found = table.find(name);
				if (found == table.end())
				{
					table.insert(std::make_pair(name, data));
					return true;
				}
				if (key == 0) found->second.m_ParameterLayoutKey = 0;
				return false;
			}

		private:
			struct KnownLayout
			{
				KnownLayout(std::uint64_t key, std::string_view shader, bool verified) : key(key), shader(shader), verified(verified) {}
				std::uint64_t key;
				std::string shader;
				bool verified;
			};
			std::map<std::string, KnownLayout> known_;
		};
	}

	template<class Library>
	struct ShaderLibraryArtifact
	{
		using Modules = ShaderCompilerSlang::target_layout::Modules;
		static std::shared_ptr<Library> Read(std::filesystem::path const& file,
			std::filesystem::path const& manifest, std::string_view backend, std::string& digest,
			Modules* descriptions = nullptr, std::string* formatVersion = nullptr)
		{
			std::ifstream header(manifest);
			if (!header) throw std::runtime_error("Missing manifest " + manifest.string() + ". Reimport shader sources.");
			std::string version, target, expected, extra;
			if (!(header >> version >> target >> expected) ||
				(version != "shLib-v1" && version != "shLib-v2" && version != "shLib-v3" && version != "shLib-v4") || header >> extra)
				throw std::runtime_error("Invalid shader manifest: " + manifest.string());
			if (target != backend) throw std::runtime_error("Manifest targets " + target);
			std::ifstream input(file, std::ios::binary | std::ios::ate);
			auto length = input.tellg();
			if (length <= 0) throw std::runtime_error("Missing or empty shader library");
			shader_library_detail::LibraryWire bytes(static_cast<size_t>(length));
			input.seekg(0);
			if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
				throw std::runtime_error("Could not read shader library");
			digest = cahash::getHash<cahash::sha256_hash>(bytes.data(), bytes.size()).toString();
			if (digest != expected) throw std::runtime_error("Shader library SHA-256 mismatch");
			if (version == "shLib-v4") bytes.Split();
			auto lib = std::make_shared<Library>();
			size_t pos = 0;
			Reader reader(bytes, pos);
			if (!ReadTables(reader, *lib, version == "shLib-v1") || !reader.ok() || pos > bytes.size() ||
				bytes.cursor != bytes.extension.size())
				throw std::runtime_error("Invalid serialized shader library");
			for (auto const& [hash, code] : lib->m_ShaderPrograms)
			{
				auto data = code.Bytecode();
				if (data.empty() || cahash::getHash<cahash::sha256_hash>(data.data(), data.size_bytes()) != hash)
					throw std::runtime_error("Shader program content mismatch");
			}
			for (auto const& [path, module] : lib->m_ShaderFiles)
				for (auto const& entry : module.entryPointToShaderProgram)
				{
					auto program = lib->m_ShaderPrograms.find(entry.programHash);
					auto name = entry.entryPointName.c_str();
					if (program == lib->m_ShaderPrograms.end())
						throw std::runtime_error("Missing shader program for entry " + std::string(name ? name : "<unnamed>"));
					if (program->second.shaderType != entry.shaderType)
						throw std::runtime_error("Shader program stage mismatch for entry " + std::string(name ? name : "<unnamed>"));
				}
			Modules layouts;
			if (version == "shLib-v3" || bytes.extended)
			{
				layouts = ShaderCompilerSlang::target_layout::DecodeLayouts(
					std::span<unsigned char const>(bytes).subspan(pos));
				if (layouts.size() != lib->m_ShaderFiles.size())
					throw std::runtime_error("Shader layout module count mismatch");
				shader_library_detail::Declarations declarations;
				for (auto const& [name, layout] : layouts)
				{
					std::filesystem::path module(name);
					if (module.has_root_path() || module.extension() != ".slang" ||
						module.lexically_normal().generic_string() != name || *module.begin() == ".." ||
						layout.target != (backend == "vulkan" ? "spirv" : "dxil"))
						throw std::runtime_error("Invalid shader layout module or target: " + name);
					module.replace_extension();
					auto file = lib->m_ShaderFiles.find(module);
					if (file == lib->m_ShaderFiles.end() ||
						layout.entries.size() != file->second.entryPointToShaderProgram.size())
						throw std::runtime_error("Invalid shader layout entries for " + name);
					size_t index = 0;
					for (auto const& entry : file->second.entryPointToShaderProgram)
					{
						auto expectedEntry = ShaderStageName(entry.shaderType) + ":" + entry.entryPointName.c_str();
						if (layout.entries.at(index++) != expectedEntry)
						{
							if (std::find(layout.entries.begin(), layout.entries.end(), expectedEntry) == layout.entries.end())
								throw std::runtime_error("Missing shader layout entry in " + name + ": " + expectedEntry);
							throw std::runtime_error("Invalid shader layout entry order in " + name + ": " + expectedEntry);
						}
					}
					declarations.Check(name, layout, file->second.reflectionData.m_ShaderStructs);
					auto& info = file->second.reflectionData.m_BindingInfo;
					auto ranges = UsesShaderBindings(layout) ? DescribeShaderBindings(layout) : ShaderBindingPlan{};
					if (bytes.extended)
					{
						ValidateShaderEntries(info, index, ranges);
						file->second.ValidateDescriptorCopies();
					}
					else
						info.m_NativeUsage.ranges.assign(ranges.size(), ShaderCompilerSlang::ShaderEntryUsage::Conservative(index));
				}
			}
			else if (pos != bytes.size()) throw std::runtime_error("Trailing shader library data");
			if (descriptions) *descriptions = std::move(layouts);
			if (formatVersion) *formatVersion = std::move(version);
			return lib;
		}

		static void Publish(Library& library, std::filesystem::path const& file, std::string const& backend, Modules const& descriptions)
		{
			shader_library_detail::LibraryWire bytes;
			cacore::codegen::CodeGenSerializer<Library>::serialize(library, bytes);
			ShaderCompilerSlang::target_layout::AppendLayouts(bytes, descriptions);
			bytes.Finish();
			// The v3 wire prefix is byte-compatible with v2. Replace its cached
			// tables on the in-memory product before publishing either file.
			library.PrepareBindings(descriptions);
			const auto digest = cahash::getHash<cahash::sha256_hash>(bytes.data(), bytes.size()).toString();
			const auto manifest = ShaderManifestPath(file);
			std::filesystem::create_directories(file.parent_path());
			std::filesystem::create_directories(manifest.parent_path());
			const auto stage = manifest.parent_path() / (manifest.filename().string() + ".staging");
			if (!std::filesystem::create_directory(stage)) throw std::runtime_error("Shader publication busy: " + stage.string());
			struct Cleanup
			{
				std::filesystem::path path;
				~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); }
			} cleanup{ stage };
			auto payload = stage / "payload";
			auto metadata = stage / "manifest";
			{
				std::ofstream out(payload, std::ios::binary);
				out.exceptions(std::ios::badbit | std::ios::failbit);
				out.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
				out.close();
				std::ofstream meta(metadata);
				meta.exceptions(std::ios::badbit | std::ios::failbit);
				meta << "shLib-v4\n" << backend << '\n' << digest << '\n';
				meta.close();
			}
			std::string verified;
			Read(payload, metadata, backend, verified);
			// Keep a recoverable copy of the old payload until its new manifest commits.
			const bool existing = std::filesystem::exists(file);
			if (existing) std::filesystem::copy_file(file, stage / "previous");
			std::filesystem::rename(payload, file);
			try { std::filesystem::rename(metadata, manifest); }
			catch (...)
			{
				if (existing) std::filesystem::rename(stage / "previous", file);
				else std::filesystem::remove(file);
				throw;
			}
		}

	private:
		using Reader = cacore::codegen::reader_t<shader_library_detail::LibraryWire>;

		template<class Map, class ReadRecord>
		static bool ReadUniqueTable(Reader& reader, Map& table, std::string_view name, ReadRecord readRecord)
		{
			using cacore::codegen::cgReadValue;
			unsigned long long count = 0;
			if (!cgReadValue(reader, count) || count > reader.size() - reader.offset()) return false;
			for (unsigned long long index = 0; index < count; ++index)
			{
				typename Map::key_type key{};
				typename Map::mapped_type value{};
				if (!cgReadValue(reader, key) || !readRecord(reader, value)) return false;
				if (!table.insert(std::make_pair(std::move(key), std::move(value))).second)
					throw std::runtime_error("Duplicate key in shader library " + std::string(name));
			}
			return true;
		}

		template<class Struct>
		static bool ReadLegacyStruct(Reader& reader, Struct& value)
		{
			using cacore::codegen::cgReadValue;
			value.m_ParameterLayoutKey = 0;
			return cgReadValue(reader, value.m_TypeName)
				&& cgReadValue(reader, value.m_StructUniforms)
				&& cgReadValue(reader, value.m_Textures)
				&& cgReadValue(reader, value.m_TextureSamplers)
				&& cgReadValue(reader, value.m_Buffers)
				&& cgReadValue(reader, value.m_SubStructReferences);
		}

		static bool ReadTables(Reader& reader, Library& library, bool legacy)
		{
			using cacore::codegen::cgReadValue;
			const auto readStruct = [legacy](Reader& r, auto& value) {
				return legacy ? ReadLegacyStruct(r, value) : cgReadValue(r, value);
			};
			const auto readFile = [&](Reader& r, auto& file) {
				// ShaderFileInfo (both backends) embeds a second copy of the
				// reflected struct table, so it also follows the manifest version.
				auto& reflection = file.reflectionData;
				if (!cgReadValue(r, file.path) || !cgReadValue(r, file.entryPointToShaderProgram)) return false;
				auto& wire = r.buffer();
				wire.programs = file.entryPointToShaderProgram.size();
				if (!wire.extended && wire.programs > 32)
					throw std::runtime_error("Legacy shader entry membership is ambiguous. Reimport shader sources.");
				return cgReadValue(r, reflection.m_BindingData)
					&& cgReadValue(r, reflection.m_VertexAttributes)
					&& ReadUniqueTable(r, reflection.m_ShaderStructs, "file reflection table", readStruct)
					&& cgReadValue(r, reflection.m_BindingInfo)
					&& cgReadValue(r, file.shaderBindingInfo);
			};
			return ReadUniqueTable(reader, library.m_ShaderFiles, "file table", readFile)
				&& ReadUniqueTable(reader, library.m_ShaderPrograms, "program table",
					[](Reader& r, auto& value) { return cgReadValue(r, value); })
				&& ReadUniqueTable(reader, library.m_ShaderStructs, "named struct table", readStruct)
				&& ReadUniqueTable(reader, library.m_ShaderRootStructs, "root struct table", readStruct);
		}
	};

	template<class Library>
	class ShaderLibraryMounts : public IShaderLibraryMounts
	{
	public:
		explicit ShaderLibraryMounts(std::string backend) : backend_(std::move(backend)) {}
		std::string const& ShaderBackend() const override { return backend_; }
		ShaderRecordingContext RecordingContext() const override { return selection_; }
		ShaderLibraryVersion AcquireShaderLibrary(std::string const& name) const override
		{
			return selection_->Resolve(name);
		}

		bool OwnsShaderLibrary(ShaderLibraryVersion const& version) const override
		{
			return version && version->owner_ == owner_;
		}

		ShaderMountResult MountShaderLibrary(std::string const& name, std::filesystem::path const& file,
			std::filesystem::path const& manifest) override
		{
			return Publish(name, nullptr, file, manifest);
		}

		ShaderMountResult ReplaceShaderLibrary(std::string const& name, ShaderLibraryVersion const& expected,
			std::filesystem::path const& file, std::filesystem::path const& manifest) override
		{
			return Publish(name, &expected, file, manifest);
		}

		bool IsCurrent(ShaderLayoutRef const& ref) const override
		{
			return ref && ref.generation && ref.generation == AcquireShaderLibrary(ref.library) &&
				ref.layout.get() == FindTargetLayoutAt(ref.generation, ref.module);
		}

		ShaderLayoutRef ResolveShaderLayout(std::string const& name, std::string const& type,
			std::string const& module = {}, std::string const& path = {}) const override
		{
			auto version = AcquireShaderLibrary(name);
			return version ? ResolveShaderLayoutAt(version, type, module, path) : ShaderLayoutRef{};
		}

		ShaderLayoutRef ResolveShaderLayoutAt(ShaderLibraryVersion const& version, std::string const& type,
			std::string const& module = {}, std::string const& path = {}) const override
		{
			namespace tl = ShaderCompilerSlang::target_layout;
			auto const& mounted = State(version);
			auto const& name = version->name;
			ShaderLayoutRef result;
			tl::Contract first;
			std::string candidates;
			bool ambiguous = false;
			for (auto const& [key, layout] : *mounted.layouts)
			{
				if (!module.empty() && key != module) continue;
				for (size_t i = 0; i < layout.nodes.size(); ++i)
				{
					auto const& n = layout.nodes[i];
					if (n.kind != "struct" || n.typeName != type || n.path.starts_with("entries.") ||
						(!path.empty() && n.path != path)) continue;
					candidates += " " + key + ":" + n.path;
					auto contract = tl::Describe(layout, i);
					// Registers belong to the shader using this object. Its ordinary
					// bytes and its logical field/range shape must be interchangeable.
					if (!result)
					{
						first = std::move(contract);
						result = {name, key, {mounted.layouts, &layout}, i, version};
					}
					else if (first.logical != contract.logical || first.physical != contract.physical)
						ambiguous = true;
				}
			}
			if (ambiguous) throw std::invalid_argument(name + "::" + type + " ambiguous shader layout:" + candidates);
			if (!result && (!module.empty() || !path.empty()))
			{
				if (IsLegacyFormatVersion(version->formatVersion))
					throw std::invalid_argument(name + "::" + type + " (" + module + ":" + path +
						") cannot use strongly-typed layout binding on legacy shader library format " +
						version->formatVersion + " (missing target_layout / texture return types). "
						"Reimport shader sources to shLib-v4 and regenerate shader parameters.");
				throw std::invalid_argument(name + "::" + type + " missing shader layout " + module + ":" + path);
			}
			return result;
		}

		ShaderCompilerSlang::target_layout::Layout const* FindTargetLayoutAt(
			ShaderLibraryVersion const& version, std::string const& module) const override
		{
			auto const& layouts = *State(version).layouts;
			auto it = layouts.find(module);
			return it == layouts.end() ? nullptr : &it->second;
		}

		ShaderCompilerSlang::target_layout::Layout const* FindTargetLayout(
			std::string const& library, std::string const& module) const override
		{
			auto version = AcquireShaderLibrary(library);
			auto result = version ? FindTargetLayoutAt(version, module) : nullptr;
			if (result)
			{
				std::lock_guard lock(metadataMutex_);
				legacyLayouts_.try_emplace(version->id, State(version).layouts);
			}
			return result;
		}
	protected:
		template<class Block>
		static void AttachLayout(Block& block, void const* owner, std::string const& library,
			ShaderLayoutRef layout, ShaderLibraryVersion version = {})
		{
			block.SetShaderOwner(owner, library, std::move(layout), std::move(version));
		}

		Library const* FindLibrary(ShaderLibraryVersion const& version) const
		{
			return version ? State(version).library.get() : nullptr;
		}

		// Only metadata actually returned by a legacy raw query needs this
		// lifetime. Never put shader programs, PSOs or version leases in here.
		using StructData = ShaderCompilerSlang::ShaderStructData;
		StructData const* StableStruct(ShaderLibraryVersion const& version, StructData const* data) const
		{
			if (!data) return nullptr;
			std::lock_guard lock(metadataMutex_);
			return &legacyStructs_[version->id].try_emplace(data, *data).first->second;
		}
	private:
		using Modules = ShaderCompilerSlang::target_layout::Modules;
		struct Mounted
		{
			std::shared_ptr<Library> library;
			std::shared_ptr<Modules> layouts = std::make_shared<Modules>();
		};

		Mounted const& State(ShaderLibraryVersion const& version) const
		{
			if (!OwnsShaderLibrary(version)) throw std::invalid_argument("Missing or foreign shader version");
			return *static_cast<Mounted const*>(version->state_.get());
		}

		std::shared_ptr<ShaderLibrarySelection> BatchSelection() override { return selection_; }

		ShaderLibraryVersion PrepareShaderLibrary(std::string const& name, std::filesystem::path const& file,
			std::filesystem::path const& manifest) override
		{
			// File IO, validation and creation of all derived backend data
			// happen before publication, outside the readers' critical section.
			std::string digest;
			std::string formatVersion;
			auto candidate = std::make_shared<Mounted>();
			candidate->library = ShaderLibraryArtifact<Library>::Read(
				file, manifest, backend_, digest, candidate->layouts.get(), &formatVersion);
			if (!candidate->layouts->empty()) candidate->library->PrepareBindings(*candidate->layouts);

			ShaderLibraryGeneration::Requirements requirements;
			for (auto const& [path, fileInfo] : candidate->library->m_ShaderFiles)
			{
				auto const& info = fileInfo.reflectionData.m_BindingInfo;
				if (info.m_BindingDataHierarchies.empty()) continue;
				auto const& root = info.m_BindingDataHierarchies.at(info.m_RootHierarchyID);
				for (auto index : root.m_SubBindingHierarchies)
					requirements[std::string(path.Get())].emplace(info.m_BindingDataHierarchies.at(index).m_Name.Get());
			}
			std::unique_lock lock(selection_->mutex_);
			if (!next_) throw std::overflow_error("Shader version limit reached");
			return ShaderLibraryVersion(new ShaderLibraryGeneration(selection_, owner_, candidate, name,
				std::move(digest), std::move(formatVersion), next_++, std::move(requirements)));
		}

		ShaderMountResult Publish(std::string const& name, ShaderLibraryVersion const* expected,
			std::filesystem::path const& file, std::filesystem::path const& manifest)
		{
			try
			{
				if (expected && !*expected) throw std::runtime_error("Stale or foreign expected shader version");
				ShaderLibraryBatch batch;
				auto candidate = batch.Add(*this, name, expected ? *expected : nullptr, file, manifest);
				ShaderMountResult result{candidate->digest, {}};
				batch.Lock();
				batch.Commit();
				return result;
			}
			catch (std::exception const& ex)
			{
				return { {}, name + " [" + backend_ + "] " + file.string() + ": " + ex.what() };
			}
		}

		std::string backend_;
		std::shared_ptr<void const> owner_ = std::make_shared<char>();
		std::shared_ptr<ShaderLibrarySelection> selection_ = std::make_shared<ShaderLibrarySelection>();
		uint64_t next_ = 1;
		mutable std::mutex metadataMutex_;
		mutable std::map<uint64_t, std::shared_ptr<Modules const>> legacyLayouts_;
		mutable std::map<uint64_t, std::map<StructData const*, StructData>> legacyStructs_;
	};
}
