#pragma once
#include "ShaderLibraryMount.h"
#include <CACore/CAHash.h>
#include <CodeGenSerialization.h>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

namespace graphics_backend
{
	namespace shader_library_detail
	{
		// A zero key preserves the legacy lookup but cannot prove compatibility.
		// Track known keys independently so an unknown variant cannot mask a conflict.
		class LayoutMerge
		{
		public:
			template<class Map>
			bool Add(Map& table, typename Map::key_type const& name, typename Map::mapped_type const& data,
				std::string_view shader)
			{
				const auto key = data.m_ParameterLayoutKey;
				if (key != 0)
				{
					const auto* lookupName = name.c_str();
					if (!lookupName || !*lookupName)
						throw std::runtime_error(std::string(shader) + ": keyed shader layout has no name");
					auto [where, added] = known_.try_emplace(lookupName, key, shader);
					if (!added && where->second.key != key)
					{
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
				KnownLayout(std::uint64_t key, std::string_view shader) : key(key), shader(shader) {}
				std::uint64_t key;
				std::string shader;
			};
			std::map<std::string, KnownLayout> known_;
		};
	}

	template<class Library>
	struct ShaderLibraryArtifact
	{
		static std::shared_ptr<Library> Read(std::filesystem::path const& file,
			std::filesystem::path const& manifest, std::string_view backend, std::string& digest)
		{
			std::ifstream header(manifest);
			if (!header) throw std::runtime_error("Missing manifest " + manifest.string() + ". Reimport shader sources.");
			std::string version, target, expected, extra;
			if (!(header >> version >> target >> expected) ||
				(version != "shLib-v1" && version != "shLib-v2") || header >> extra)
				throw std::runtime_error("Invalid shader manifest: " + manifest.string());
			if (target != backend) throw std::runtime_error("Manifest targets " + target);
			std::ifstream input(file, std::ios::binary | std::ios::ate);
			auto length = input.tellg();
			if (length <= 0) throw std::runtime_error("Missing or empty shader library");
			std::vector<unsigned char> bytes(static_cast<size_t>(length));
			input.seekg(0);
			if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
				throw std::runtime_error("Could not read shader library");
			digest = cahash::getHash<cahash::sha256_hash>(bytes.data(), bytes.size()).toString();
			if (digest != expected) throw std::runtime_error("Shader library SHA-256 mismatch");
			auto lib = std::make_shared<Library>();
			size_t pos = 0;
			Reader reader(bytes, pos);
			if (!ReadTables(reader, *lib, version == "shLib-v1") || !reader.ok() || pos != bytes.size())
				throw std::runtime_error("Invalid serialized shader library");
			return lib;
		}

		static void Publish(Library const& library, std::filesystem::path const& file, std::string const& backend)
		{
			std::vector<unsigned char> bytes;
			cacore::codegen::CodeGenSerializer<Library>::serialize(library, bytes);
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
				meta << "shLib-v2\n" << backend << '\n' << digest << '\n';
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
		using Reader = cacore::codegen::reader_t<std::vector<unsigned char>>;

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
				return cgReadValue(r, file.path)
					&& cgReadValue(r, file.entryPointToShaderProgram)
					&& cgReadValue(r, reflection.m_BindingData)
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
		ShaderMountResult MountShaderLibrary(std::string const& name, std::filesystem::path const& file,
			std::filesystem::path const& manifest) override
		{
			try
			{
				if (name.empty() || name.find("::") != name.npos) throw std::runtime_error("Invalid library name");
				if (libraries_.contains(name)) throw std::runtime_error("Duplicate library name");
				std::string digest;
				auto lib = ShaderLibraryArtifact<Library>::Read(file, manifest, backend_, digest);
				libraries_.emplace(name, std::move(lib));
				return { std::move(digest), {} };
			}
			catch (std::exception const& ex)
			{
				return { {}, name + " [" + backend_ + "] " + file.string() + ": " + ex.what() };
			}
		}
	protected:
		Library const* FindLibrary(std::string const& name) const
		{
			auto it = libraries_.find(name);
			return it == libraries_.end() ? nullptr : it->second.get();
		}
	private:
		std::string backend_;
		std::map<std::string, std::shared_ptr<Library>> libraries_;
	};
}
