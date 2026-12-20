#pragma once
#include <ShaderLibraryMount.h>
#include <sha256.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

// Host bootstrap runs before LinkModules, since Boot already loads GameScripts.
// Read the commit record once. Later publications must not change either path.
namespace editor_startup
{
    namespace fs = std::filesystem;
    inline std::string Digest(fs::path const& path)
    {
        std::ifstream input(path, std::ios::binary);
        SHA256 hash;
        char bytes[65536];
        while (input)
        {
            input.read(bytes, sizeof(bytes));
            hash.add(bytes, static_cast<size_t>(input.gcount()));
        }
        if (!input.eof() || input.bad()) throw std::runtime_error("Cannot read " + path.string());
        return hash.getHash();
    }

    struct Release
    {
        fs::path assembly;
        fs::path library;
        std::string digest;
    };

    inline Release Select(fs::path const& project, std::string const& target)
    {
        auto store = project / ".cascaded" / "shader-reload" / target;
        auto marker = store / "current";
        if (!fs::exists(marker)) return {};
        std::string id, game, library, manifest, trailing;
        std::ifstream stream(marker);
        if (!(stream >> id >> game >> library >> manifest) || (stream >> trailing) ||
            id.size() != 32 || id.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::runtime_error("Invalid project commit record " + marker.string());
        auto root = store / id;
        auto dll = root / "game" / "GameScripts.dll";
        auto file = root / "CAAssets" / (target == "vulkan" ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
        if (Digest(dll) != game || Digest(file) != library ||
            Digest(graphics_backend::ShaderManifestPath(file)) != manifest)
            throw std::runtime_error("Incomplete project shader release " + root.string());
        return {dll, file, library};
    }
}
