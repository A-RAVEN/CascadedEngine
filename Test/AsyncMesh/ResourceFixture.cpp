#include "ResourceFixture.h"
#include "MeshLoading.h"

#include <array>
#include <atomic>
#include <chrono>
#include <sstream>
#include <string>
#include <string_view>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>

namespace
{
    using namespace async_mesh;
    using Clock = std::chrono::steady_clock;
    std::atomic<int> live{}, parts{};

    uint64_t Elapsed(Clock::time_point start)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    }

    struct Material
    {
        std::string mesh, texture, tint;
    };

    Material Parse(const Bytes& bytes)
    {
        std::istringstream stream(std::string(bytes.begin(), bytes.end()));
        auto field = [&](std::string_view prefix) {
            std::string s;
            if (!std::getline(stream, s) || !s.starts_with(prefix))
                throw std::runtime_error("Invalid material field");
            if (s.ends_with('\r')) s.pop_back();
            return s.substr(prefix.size());
        };
        Material result{field("mesh="), field("texture="), field("tint=")};
        if (stream.peek() != EOF || result.tint != "FFFFFFFF")
            throw std::runtime_error("Invalid material");
        return result;
    }

    struct Part
    {
        using Value = std::variant<MeshHandle, Bytes, Material>;
        Part(std::string id, Value data) : id(std::move(id)), data(std::move(data)) { ++parts; }
        ~Part() { --parts; }
        std::string id;
        Value data;
    };

    using Input = std::shared_ptr<const Part>;
    using Bundle = std::array<Input, 3>;
    using Handle = std::variant<Input, Bundle>;

    Part::Value DecodePart(int branch, const Path& path, const Bytes& bytes)
    {
        if (branch == 0) return Decode(path, bytes);
        if (branch == 2) return Parse(bytes);

        int width = 0, height = 0, channels = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4),
            stbi_image_free);
        if (!pixels || width != 1300 || height != 500) throw std::runtime_error("Unexpected PNG");
        return Bytes(pixels.get(), pixels.get() + width * height * 4);
    }
}

void* ResourceLoad(int branch, int fault, uint64_t* readNs, uint64_t* decodeNs, int* error) noexcept
{
    if (!error || !readNs || !decodeNs) return nullptr;
    *error = -1;
    *readNs = *decodeNs = 0;
    if (branch < 0 || branch >= 3 || fault < 0 || fault > 3) return nullptr;
    try
    {
        const Path dir = "Test/AsyncMesh/fixtures";
        const std::array<Path, 3> files{
            dir / (fault == 2 ? "truncated.mesh" : "triangle.mesh"),
            fault == 1 ? "Test/AsyncMesh/fixtures/absent.png" : "CAResources/Images/vulkanlogo.png",
            dir / (fault == 3 ? "missing-reference.material" : "triangle.material")
        };
        const auto& path = files[branch];
        auto start = Clock::now();
        auto bytes = ReadFile(path);
        *readNs = Elapsed(start);
        start = Clock::now();
        auto value = DecodePart(branch, path, bytes);
        auto handle = new Handle(std::make_shared<const Part>(path.filename().string(), std::move(value)));
        *decodeNs = Elapsed(start);
        *error = 0;
        return handle;
    }
    catch (const LoadError& e)
    {
        if (branch == 1 && e.stage == Stage::Read) *error = 1;
        if (branch == 0 && e.stage == Stage::Decode) *error = 2;
    }
    catch (...) { }
    return nullptr;
}

void* ResourceJoin(void* mesh, void* texture, void* material, int* error) noexcept
{
    if (!error) return nullptr;
    *error = -1;
    if (!mesh || !texture || !material) return nullptr;
    try
    {
        Bundle inputs{std::get<Input>(*static_cast<Handle*>(mesh)),
                      std::get<Input>(*static_cast<Handle*>(texture)),
                      std::get<Input>(*static_cast<Handle*>(material))};
        const auto& refs = std::get<Material>(inputs[2]->data);
        if (refs.mesh != inputs[0]->id || refs.texture != inputs[1]->id)
        {
            *error = 3;
            return nullptr;
        }
        auto result = new Handle(std::move(inputs));
        ++live;
        *error = 0;
        return result;
    }
    catch (...) { return nullptr; }
}

uint32_t ResourceDigest(void* bundle) noexcept
{
    if (!bundle) return 0;
    auto* inputs = std::get_if<Bundle>(static_cast<Handle*>(bundle));
    if (!inputs) return 0;
    const auto& mesh = *std::get<MeshHandle>((*inputs)[0]->data);
    if (mesh.vertexCount != 3 || mesh.indexCount != 3) return 0;
    uint32_t hash = 2166136261u;
    auto mix = [&](const auto& data) {
        for (uint8_t byte : data) hash = (hash ^ byte) * 16777619u;
    };
    mix(mesh.vertices);
    mix(mesh.indices);
    mix(std::get<Bytes>((*inputs)[1]->data));
    const auto& m = std::get<Material>((*inputs)[2]->data);
    mix(std::string_view("mesh=")); mix(m.mesh);
    mix(std::string_view("\ntexture=")); mix(m.texture);
    mix(std::string_view("\ntint=")); mix(m.tint);
    return hash;
}

void ResourceRelease(void* handle) noexcept
{
    auto* owned = static_cast<Handle*>(handle);
    if (!owned) return;
    const bool bundle = std::holds_alternative<Bundle>(*owned);
    delete owned;
    if (bundle) --live;
}

int ResourceLive() noexcept { return live.load(); }
int ResourceParts() noexcept { return parts.load(); }
