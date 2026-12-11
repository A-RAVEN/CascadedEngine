#pragma once
#include "ShaderLibraryMount.h"
#include <CACore/CAHash.h>
#include <CodeGenSerialization.h>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <vector>

namespace graphics_backend
{
	template<class Library>
	struct ShaderLibraryArtifact
	{
		static std::shared_ptr<Library> Read(std::filesystem::path const& file,
			std::filesystem::path const& manifest, std::string_view backend, std::string& digest)
		{
			std::ifstream header(manifest);
			if (!header) throw std::runtime_error("Missing manifest " + manifest.string() + ". Reimport shader sources.");
			std::string version, target, expected, extra;
			if (!(header >> version >> target >> expected) || version != "shLib-v1" || header >> extra)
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
			if (!cacore::codegen::CodeGenSerializer<Library>::deserialize(*lib, bytes, pos) || pos != bytes.size())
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
				meta << "shLib-v1\n" << backend << '\n' << digest << '\n';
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
