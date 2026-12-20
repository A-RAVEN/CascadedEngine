#pragma once
#include <Compiler.h>
#include <slang-com-ptr.h>
#include <sha256.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string_view>

namespace ShaderCompilerSlang
{
	// slang_createBlob requires a positive size. An empty include is still a
	// successful read, with the SHA-256 of the empty byte sequence.
	class PathBlob final : public ISlangBlob
	{
		std::atomic<uint32_t> m_refCount{1};
		std::u8string text;
	public:
		explicit PathBlob(std::u8string value) : text(std::move(value)) {}
		SLANG_IUNKNOWN_QUERY_INTERFACE
		SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return ++m_refCount; }
		SLANG_NO_THROW uint32_t SLANG_MCALL release() override
		{
			auto n = --m_refCount;
			if (!n) delete this;
			return n;
		}
		SLANG_NO_THROW const void* SLANG_MCALL getBufferPointer() override { return text.c_str(); }
		SLANG_NO_THROW size_t SLANG_MCALL getBufferSize() override { return text.size(); }

	private:
		ISlangUnknown* getInterface(SlangUUID const& id)
		{
			return id == ISlangUnknown::getTypeGuid() || id == ISlangBlob::getTypeGuid() ? this : nullptr;
		}
	};

	class DependencyFileSystem final : public ISlangFileSystemExt
	{
	public:
		SLANG_IUNKNOWN_QUERY_INTERFACE
		SLANG_IUNKNOWN_ADD_REF
		SLANG_NO_THROW uint32_t SLANG_MCALL release() override
		{
			auto remaining = --m_refCount;
			if (!remaining) delete this;
			return remaining;
		}

		SLANG_NO_THROW void* SLANG_MCALL castAs(SlangUUID const& id) override { return getInterface(id); }

		SLANG_NO_THROW SlangResult SLANG_MCALL loadFile(char const* path, ISlangBlob** outBlob) override
		{
			if (!outBlob || !path) return SLANG_E_INVALID_ARG;
			*outBlob = nullptr;
			try
			{
				std::lock_guard lock(m_Mutex);
				auto file = Absolute(path);
				auto key = file.generic_string();
				if (std::filesystem::path(key) != file)
					Reject(std::string("Cannot represent Slang file path: ") + path);

				std::error_code error;
				auto status = std::filesystem::status(file, error);
				if (status.type() == std::filesystem::file_type::not_found)
				{
					Record(key, {});
					return SLANG_E_NOT_FOUND;
				}
				if (error || !std::filesystem::is_regular_file(status))
				{
					Reject("Cannot verify Slang candidate: " + key);
					return SLANG_E_CANNOT_OPEN;
				}

				std::ifstream input(file, std::ios::binary);
				std::string bytes;
				char block[16384];
				while (input)
				{
					input.read(block, sizeof(block));
					bytes.append(block, static_cast<size_t>(input.gcount()));
				}
				if (!input.eof() || input.bad())
				{
					Reject("Cannot read Slang file: " + key);
					return SLANG_E_CANNOT_OPEN;
				}

				Record(key, SHA256{}(bytes));
				*outBlob = bytes.empty() ? new PathBlob({}) : slang_createBlob(bytes.data(), bytes.size());
				if (*outBlob) return SLANG_OK;
				Reject("Cannot create Slang blob: " + key);
				return SLANG_FAIL;
			}
			catch (...)
			{
				// No C++ exceptions may cross the SDK boundary.
				m_Incomplete = true;
				return SLANG_E_INTERNAL_FAIL;
			}
		}

		SLANG_NO_THROW SlangResult SLANG_MCALL getPathType(char const* path, SlangPathType* type) override
		{
			try
			{
				auto file = Absolute(path);
				std::error_code ec;
				auto status = std::filesystem::status(file, ec);
				if (status.type() == std::filesystem::file_type::not_found)
				{
					std::lock_guard lock(m_Mutex);
					Record(file.generic_string(), {});
					return SLANG_E_NOT_FOUND;
				}
				if (ec) { m_Incomplete = true; return SLANG_E_CANNOT_OPEN; }
				*type = std::filesystem::is_directory(status) ? SLANG_PATH_TYPE_DIRECTORY : SLANG_PATH_TYPE_FILE;
				return SLANG_OK;
			}
			catch (...) { m_Incomplete = true; return SLANG_FAIL; }
		}

		// The SDK's default disk identity is the native absolute path. Returning
		// only ISlangFileSystem lets Slang synthesize filename:hash identities,
		// changing debug information in every SPIR-V module.
		SLANG_NO_THROW SlangResult SLANG_MCALL getFileUniqueIdentity(char const* path, ISlangBlob** blob) override
		{
			SlangPathType type;
			auto status = getPathType(path, &type);
			if (SLANG_FAILED(status)) return status;
			return getPath(PathKind::Canonical, path, blob);
		}

		SLANG_NO_THROW SlangResult SLANG_MCALL getPath(PathKind kind, char const* path, ISlangBlob** blob) override
		{
			try
			{
				auto file = std::filesystem::path(std::u8string_view(reinterpret_cast<char8_t const*>(path)));
				auto value = kind == PathKind::Canonical ? Absolute(path).make_preferred().u8string()
					: file.lexically_normal().generic_u8string();
				*blob = new PathBlob(value);
				return SLANG_OK;
			}
			catch (...) { m_Incomplete = true; return SLANG_FAIL; }
		}

		SLANG_NO_THROW SlangResult SLANG_MCALL calcCombinedPath(SlangPathType type, char const* from,
			char const* path, ISlangBlob** blob) override
		{
			try
			{
				std::filesystem::path base(std::u8string_view(reinterpret_cast<char8_t const*>(from)));
				if (type == SLANG_PATH_TYPE_FILE) base = base.parent_path();
				auto item = std::filesystem::path(std::u8string_view(reinterpret_cast<char8_t const*>(path)));
				*blob = new PathBlob((base / item).lexically_normal().generic_u8string());
				return SLANG_OK;
			}
			catch (...) { m_Incomplete = true; return SLANG_FAIL; }
		}

		SLANG_NO_THROW void SLANG_MCALL clearCache() override {}
		SLANG_NO_THROW OSPathKind SLANG_MCALL getOSPathKind() override { return OSPathKind::Direct; }
		SLANG_NO_THROW SlangResult SLANG_MCALL enumeratePathContents(char const* path,
			FileSystemContentsCallBack callback, void* data) override
		{
			try
			{
				m_Incomplete = true; // Enumeration requires a directory membership snapshot.
				for (auto const& entry : std::filesystem::directory_iterator(Absolute(path)))
				{
					auto name = entry.path().filename().u8string();
					callback(entry.is_directory() ? SLANG_PATH_TYPE_DIRECTORY : SLANG_PATH_TYPE_FILE,
						reinterpret_cast<char const*>(name.c_str()), data);
				}
				return SLANG_OK;
			}
			catch (...) { return SLANG_E_CANNOT_OPEN; }
		}

		bool Finish(slang::ISession* session, ShaderCompileTrace& trace)
		{
			// Run after code generation, while the session still owns the modules.
			// Never fill gaps by re-reading files that Slang may have seen earlier.
			try
			{
				auto count = session ? session->getLoadedModuleCount() : 0;
				if (count <= 0) Reject("No loaded Slang modules");
				for (SlangInt i = 0; i < count; ++i)
				{
					auto module = session->getLoadedModule(i);
					auto dependencies = module ? module->getDependencyFileCount() : 0;
					if (dependencies <= 0) Reject("Missing Slang module dependency list");
					for (SlangInt32 j = 0; j < dependencies; ++j)
					{
						auto path = module->getDependencyFilePath(j);
						if (!path || !*path)
						{
							Reject("Unnamed Slang dependency");
							continue;
						}
						auto file = m_Files.find(Absolute(path).generic_string());
						if (file == m_Files.end() || file->second.empty())
							Reject(std::string("Unobserved Slang dependency: ") + path);
					}
				}
			}
			catch (std::exception const& error) { Reject(error.what()); }
			if (m_Incomplete) Reject("Slang file tracking failed");
			trace.files = std::move(m_Files);
			trace.uncacheable = std::move(m_Reason);
			return !m_Changed;
		}

	private:
		ISlangUnknown* getInterface(SlangUUID const& id)
		{
			return id == ISlangUnknown::getTypeGuid() || id == ISlangCastable::getTypeGuid() ||
				id == ISlangFileSystemExt::getTypeGuid() || id == ISlangFileSystem::getTypeGuid() ? this : nullptr;
		}

		static std::filesystem::path Absolute(std::string_view path)
		{
			// Keep the searched name even when a directory or file is a symlink.
			auto utf8 = std::u8string(path.begin(), path.end());
			return std::filesystem::absolute(utf8).lexically_normal();
		}

		void Record(std::string const& path, std::string const& digest)
		{
			auto [file, inserted] = m_Files.emplace(path, digest);
			if (!inserted && file->second != digest)
			{
				m_Changed = true;
				m_Reason = "Slang input changed during compilation: " + path;
			}
		}

		void Reject(std::string reason)
		{
			if (m_Reason.empty()) m_Reason = std::move(reason);
		}

		std::atomic<uint32_t> m_refCount{0};
		std::mutex m_Mutex;
		std::atomic<bool> m_Incomplete{false};
		bool m_Changed = false;
		std::map<std::string, std::string> m_Files;
		std::string m_Reason;
	};
}
