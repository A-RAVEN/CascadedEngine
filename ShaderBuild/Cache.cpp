#include "Cache.h"
#include <ShaderTargetLayoutCodec.h>
#include <Windows.h>
#include <sha256.h>
#include <fstream>
#include <stdexcept>

namespace shader_build::cache
{
    namespace fs = std::filesystem;
    namespace
    {
        namespace wire = ShaderCompilerSlang::target_layout::wire;
        using ResultCodec = cacore::codegen::CodeGenSerializer<ShaderCompilerSlang::ShaderCompileTargetResult>;
        constexpr uint64_t version = 1;

        // Readers hold this only while copying the file. On Windows an open
        // ifstream can prevent even an atomic replacement by another process.
        struct KeyLock
        {
            HANDLE handle;
            explicit KeyLock(std::string const& key)
                : handle(CreateMutexA(nullptr, FALSE, ("Local\\CascadedEngine.ShaderBuild." + key).c_str()))
            {
                if (!handle) throw std::runtime_error("Cannot create shader cache mutex");
                auto status = WaitForSingleObject(handle, INFINITE);
                if (status == WAIT_OBJECT_0 || status == WAIT_ABANDONED) return;
                CloseHandle(handle);
                throw std::runtime_error("Cannot lock shader cache");
            }
            KeyLock(KeyLock const&) = delete;
            KeyLock& operator=(KeyLock const&) = delete;
            ~KeyLock() { ReleaseMutex(handle); CloseHandle(handle); }
        };

        wire::Bytes Encode(std::string const& key, Module const& module)
        {
            wire::Bytes bytes;
            wire::Encoder out{bytes};
            auto writeMap = [&](auto const& map) {
                out.Write(uint64_t(map.size()));
                for (auto const& [name, value] : map) { out.Write(name); out.Write(value); }
            };
            out.Write(version);
            out.Write(key);
            out.Write(module.name);
            writeMap(module.trace.files);
            auto const& artifact = module.artifact;
            out.Write(artifact.modules);
            writeMap(artifact.macros);
            out.Write(artifact.parameterLayout);
            out.Write(artifact.layout);
            ResultCodec::serialize(artifact.result, bytes);
            return bytes;
        }

        Module Decode(std::string const& key, wire::Bytes const& bytes)
        {
            wire::Decoder in{bytes};
            auto readMap = [&](auto& map) {
                for (auto n = in.Count(); n; --n)
                {
                    std::string name;
                    in.Read(name);
                    auto [it, added] = map.try_emplace(name);
                    if (!added) throw std::runtime_error("Duplicate shader cache field");
                    in.Read(it->second);
                }
            };
            if (in.Integer() != version) throw std::runtime_error("cache version mismatch");
            std::string identity;
            in.Read(identity);
            if (identity != key) throw std::runtime_error("cache identity mismatch");
            Module module{};
            in.Read(module.name);
            readMap(module.trace.files);
            auto& artifact = module.artifact;
            in.Read(artifact.modules);
            readMap(artifact.macros);
            in.Read(artifact.parameterLayout);
            in.Read(artifact.layout);
            size_t offset = 0;
            if (!ResultCodec::deserialize(artifact.result, in.bytes, offset) || offset != in.bytes.size() ||
                module.trace.files.empty() || artifact.layout.target != Label(artifact.result.targetType))
                throw std::runtime_error("invalid shader cache payload");
            return module;
        }

        // Length and SHA-256 cover a single payload containing both index and artifact.
        wire::Bytes Load(Path const& file, std::string const& key)
        {
            wire::Bytes bytes;
            std::string digest(2 * SHA256::HashBytes, '\0');
            {
                KeyLock lock(key);
                std::ifstream input(file, std::ios::binary | std::ios::ate);
                if (!input) throw std::runtime_error("cache miss");
                std::streamoff size = input.tellg();
                uint64_t length;
                input.seekg(0);
                if (!input.read(reinterpret_cast<char*>(&length), sizeof(length)) ||
                    !input.read(digest.data(), digest.size()) ||
                    size < 0 || length < sizeof(version) ||
                    length != static_cast<uint64_t>(size) - sizeof(length) - digest.size())
                    throw std::runtime_error("cache length mismatch");
                bytes.resize(length);
                if (!input.read(reinterpret_cast<char*>(bytes.data()), length))
                    throw std::runtime_error("truncated shader cache payload");
            }
            if (SHA256{}(bytes.data(), bytes.size()) != digest)
                throw std::runtime_error("cache digest mismatch");
            return bytes;
        }
    }

    std::string Changed(Trace const& trace)
    {
        for (auto const& [name, expected] : trace.files)
        {
            Path file(name);
            std::error_code ec;
            bool exists = fs::exists(file, ec);
            if (ec) return "cannot check dependency: " + name;
            if (expected.empty())
            {
                if (exists) return "dependency appeared: " + name;
                continue;
            }
            if (!exists) return "dependency missing: " + name;
            std::ifstream input(file, std::ios::binary);
            SHA256 hash;
            char buffer[65536];
            while (input)
            {
                input.read(buffer, sizeof(buffer));
                hash.add(buffer, static_cast<size_t>(input.gcount()));
            }
            if (input.bad() || !input.eof()) return "cannot read dependency: " + name;
            if (hash.getHash() != expected) return "dependency changed: " + name;
        }
        return {};
    }

    bool Read(Path const& directory, std::string const& key, Module& output, std::string& reason)
    {
        try
        {
            auto module = Decode(key, Load(directory / (key + ".bin"), key));
            reason = Changed(module.trace);
            if (!reason.empty()) return false;
            output = std::move(module);
            return true;
        }
        catch (std::exception const& error)
        {
            reason = error.what();
            return false;
        }
    }

    void Store(Path const& directory, std::string const& key, Module const& module)
    {
        if (module.trace.files.empty() || !module.trace.uncacheable.empty())
            throw std::runtime_error("Incomplete shader dependency trace for " + module.name);
        auto verify = [&] {
            if (auto change = Changed(module.trace); !change.empty()) throw std::runtime_error(change);
        };
        verify();
        auto bytes = Encode(key, module);
        uint64_t length = bytes.size();
        auto digest = SHA256{}(bytes.data(), bytes.size());
        fs::create_directories(directory);
        auto file = directory / (key + ".bin");
        auto temporary = directory / (key + ".tmp." + std::to_string(GetCurrentProcessId()) +
            "." + std::to_string(GetCurrentThreadId()));
        try
        {
            std::ofstream output(temporary, std::ios::binary);
            output.exceptions(std::ios::failbit | std::ios::badbit);
            output.write(reinterpret_cast<char const*>(&length), sizeof(length));
            output.write(digest.data(), digest.size());
            output.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
            output.close();
            KeyLock lock(key);
            verify();
            fs::rename(temporary, file);
        }
        catch (...)
        {
            std::error_code ignored;
            fs::remove(temporary, ignored);
            throw;
        }
    }
}
