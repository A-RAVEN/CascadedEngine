#include "ResourceFixture.h"
#include "MeshLoading.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <shared_mutex>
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
    using Bundle = std::array<Input, 6>;
    using Handle = std::variant<Input, Bundle>;

    // No replacement policy. Each process measures one fixed set of pinned immutable inputs.
    constexpr std::array<int, 4> textures{1, 3, 4, 5};
    std::shared_mutex configuration;
    bool multi = false;
    Bundle residentInputs{};
    std::atomic<int> hits{};

    Part::Value DecodePart(int branch, const Path& path, const Bytes& bytes, bool large)
    {
        if (branch == 0) return Decode(path, bytes);
        if (branch == 2) return Parse(bytes);

        int width = 0, height = 0, channels = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4),
            stbi_image_free);
        if (!pixels || width != (large ? 1024 : 1300) || height != (large ? 1024 : 500))
            throw std::runtime_error("Unexpected PNG");
        return Bytes(pixels.get(), pixels.get() + width * height * 4);
    }

    Input LoadInput(int branch, int fault, bool large, uint64_t& read, uint64_t& decode)
    {
        Path path;
        if (branch == 0)
            path = fault == 2 ? "Test/AsyncMesh/fixtures/truncated.mesh" : "Test/AsyncMesh/fixtures/triangle.mesh";
        else if (branch == 1 && fault == 1)
            path = "Test/AsyncMesh/fixtures/absent.png";
        else if (large)
        {
            constexpr const char* names[]{"", "plane0.png", "all.material", "plane1.png", "plane2.png", "plane3.png"};
            path = Path("tmp/async-mesh-textures") / (branch == 2 && fault == 3 ? "missing.material" : names[branch]);
        }
        else if (branch == 2)
            path = fault == 3 ? "Test/AsyncMesh/fixtures/missing-reference.material" : "Test/AsyncMesh/fixtures/triangle.material";
        else
            path = "CAResources/Images/vulkanlogo.png";

        auto start = Clock::now();
        auto bytes = ReadFile(path);
        read = Elapsed(start);
        start = Clock::now();
        auto value = DecodePart(branch, path, bytes, large);
        auto result = std::make_shared<const Part>(path.filename().string(), std::move(value));
        decode = Elapsed(start);
        return result;
    }
}

int ResourceConfigureTextures(int resident) noexcept
{
    if (resident < -1 || resident > static_cast<int>(textures.size())) return 0;
    try
    {
        std::unique_lock lock(configuration);
        int pinned = 0;
        for (const auto& input : residentInputs)
        {
            if (!input) continue;
            if (input.use_count() != 1) return 0;
            ++pinned;
        }
        if (live.load() || parts.load() != pinned) return 0;
        Bundle next{};
        for (int i = 0; i < resident; ++i)
        {
            uint64_t read{}, decode{};
            next[textures[i]] = LoadInput(textures[i], 0, true, read, decode);
        }
        residentInputs.swap(next);
        multi = resident >= 0;
        hits = 0;
        return 1;
    }
    catch (...) { return 0; }
}

int ResourceCacheHits() noexcept { return hits.load(); }

int ResourcePlan(int workers, uint32_t* masks, int capacity) noexcept
{
    if (workers < 1 || !masks || capacity < 1) return 0;
    try
    {
        std::shared_lock lock(configuration);
        if (!multi) return 0;
        std::array<uint32_t, textures.size()> groups{};
        groups[0] = (1u << 0) | (1u << 2); // Keep mesh and material I/O off the caller too.
        int missing = 0;
        for (int index : textures)
        {
            int group = residentInputs[index] ? 0 : missing++ % workers;
            groups[group] |= 1u << index;
        }
        int jobs = (std::max)(1, (std::min)(workers, missing));
        if (capacity < jobs) return 0;
        std::copy_n(groups.begin(), jobs, masks);
        return jobs;
    }
    catch (...) { return 0; }
}

void* ResourceLoad(int branch, int fault, uint64_t* readNs, uint64_t* decodeNs, int* error) noexcept
{
    if (!error || !readNs || !decodeNs) return nullptr;
    *error = -1;
    *readNs = *decodeNs = 0;
    if (branch < 0 || fault < 0 || fault > 3) return nullptr;
    try
    {
        std::shared_lock lock(configuration);
        if (branch >= (multi ? 6 : 3)) return nullptr;
        const auto& cached = residentInputs[branch];
        bool hit = cached && !(branch == 1 && fault == 1);
        auto handle = new Handle(hit ? cached : LoadInput(branch, fault, multi, *readNs, *decodeNs));
        if (hit) ++hits;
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
    void* handles[]{mesh, texture, material};
    return ResourceJoinMany(handles, 3, error);
}

void* ResourceJoinMany(void* const* handles, int count, int* error) noexcept
{
    if (!error) return nullptr;
    *error = -1;
    if (!handles) return nullptr;
    try
    {
        std::shared_lock lock(configuration);
        if (count != (multi ? 6 : 3)) return nullptr;
        Bundle inputs{};
        for (int i = 0; i < count; ++i)
        {
            if (!handles[i]) return nullptr;
            inputs[i] = std::get<Input>(*static_cast<Handle*>(handles[i]));
        }
        const auto& refs = std::get<Material>(inputs[2]->data);
        std::string ids = inputs[1]->id;
        for (int i = 3; i < count; ++i) ids += "," + inputs[i]->id;
        if (refs.mesh != inputs[0]->id || refs.texture != ids)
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
    for (int index : textures)
        if (const auto& texture = (*inputs)[index]) mix(std::get<Bytes>(texture->data));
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
