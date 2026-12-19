#pragma once
#include <CRenderBackend.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace graphics_backend
{
    // Standalone numeric records keep their Slang shape, even for equally
    // sized values. A field within a named record needs no additional tag.
    template<class T, size_t N>
    struct ShaderVector final : std::array<T, N> { using ShaderRecord = void; };

    template<class T, size_t Rows, size_t Columns>
    struct ShaderMatrix final : std::array<T, Rows * Columns> { using ShaderRecord = void; };

    template<class T, size_t N>
    struct ShaderArray final : std::array<T, N> { using ShaderRecord = void; };

    // Generated factories select the writer from the declaration before
    // allocation. An erased GPUBuffer cannot be wrapped back into a typed one.
    template<class T>
    class ShaderBuffer
    {
    public:
        using Writer = void (*)(std::span<T const>, std::span<unsigned char>);

        static ShaderBuffer Create(CRenderBackend& device, castl::shared_ptr<ShaderStruct> const& block,
            char const* key, uint64_t count, Writer writer)
        {
            if (!key || !writer) throw std::invalid_argument("Missing shader buffer declaration or writer");
            return ShaderBuffer(device.CreateShaderBuffer(block, key, count), writer);
        }

        castl::shared_ptr<GPUBuffer> Resource() const { return resource_; }
        operator castl::shared_ptr<GPUBuffer>() const { return Resource(); }
        uint32_t Stride() const { return resource_ ? resource_->ShaderStride() : 0; }

    private:
        friend class GPUGraph;
        ShaderBuffer(castl::shared_ptr<GPUBuffer> resource, Writer writer)
            : resource_(std::move(resource)), writer_(writer) {}
        void Write(std::span<T const> records, std::span<unsigned char> destination) const
        {
            writer_(records, destination);
        }
        castl::shared_ptr<GPUBuffer> resource_;
        Writer writer_;
    };
}

namespace graphics_backend::typed_shader
{
    // Keep the scalar and access contracts in the C++ field type.
    template<std::size_t N>
    struct Tag
    {
        char text[N];
        constexpr Tag(char const (&value)[N]) { std::copy_n(value, N, text); }
    };

    // A saved proxy owns a reference to the block, never to a parent proxy.
    // Copy on move as well. Assignment must not silently redirect a field.
    class Reference
    {
        castl::shared_ptr<ShaderStruct> owner_;
        std::string coordinate_;
        template<class, Tag, uint32_t, uint32_t> friend class Value;
        template<Tag, uint64_t> friend class Texture;
        template<Tag, uint64_t> friend class StructuredBuffer;
        friend class Sampler;
        ShaderStruct& Object() const { return *owner_; }
        char const* Key() const { return coordinate_.c_str(); }
    public:
        explicit Reference(castl::shared_ptr<ShaderStruct> const& owner) : owner_(owner)
        {
            if (!owner_) throw std::invalid_argument("Missing declared shader block");
        }
        Reference(Reference const&) = default;
        Reference& operator=(Reference const&) = delete;

        Reference Field(uint64_t ordinal, char const* name) const
        {
            Reference result = Child(ordinal);
            result.coordinate_ += ':';
            result.coordinate_ += name;
            return result;
        }
        Reference Child(uint64_t ordinal) const
        {
            Reference result(*this);
            result.coordinate_ += coordinate_.empty() ? '#' : '/';
            result.coordinate_ += std::to_string(ordinal);
            return result;
        }
        castl::shared_ptr<ShaderStruct> Validated() const
        {
            owner_->ValidateComplete();
            return owner_;
        }
    };

    template<class Element, uint64_t N>
    class Array
    {
        Reference ref_;
    public:
        explicit Array(Reference const& ref) : ref_(ref) {}
        static constexpr uint64_t size() { return N; }
        Element operator[](uint64_t i) const
        {
            if (i >= N) throw std::out_of_range("Shader array index " + std::to_string(i) +
                " outside length " + std::to_string(N));
            return Element(ref_.Child(i));
        }
    };

    struct HalfBits { uint16_t bits; };

    // Vectors and matrices are packed in logical row order. ShaderStruct owns
    // the mapping to physical components and any target-specific padding.
    template<class T, Tag Scalar, uint32_t Rows, uint32_t Columns>
    class Value
    {
        static_assert(std::endian::native == std::endian::little);
        static constexpr uint32_t Count = Rows * Columns;
        using Wire = std::conditional_t<std::is_same_v<T, bool>, uint32_t, T>;
        Reference ref_;
        static auto& Component(auto& data, uint32_t i)
        {
            if constexpr (Count == 1) return data;
            else return data[i];
        }
    public:
        using Data = std::conditional_t<Count == 1, T, std::array<T, Count>>;
        explicit Value(Reference const& ref) : ref_(ref) {}
        Value(Value const&) = default;

        Value& operator=(Data const& data)
        {
            std::array<Wire, Count> words;
            for (uint32_t i = 0; i < Count; ++i) words[i] = Component(data, i);
            ref_.Object().WriteLogical(ref_.Key(), Scalar.text, words.data(), sizeof(Wire) * Count);
            return *this;
        }
        Data Get() const
        {
            Data result{};
            for (uint32_t i = 0; i < Count; ++i)
            {
                auto bits = ref_.Object().ReadLogical(ref_.Key(), Scalar.text, i);
                Wire word;
                std::memcpy(&word, &bits, sizeof(Wire));
                Component(result, i) = static_cast<T>(word);
            }
            return result;
        }
        operator Data() const { return Get(); }
        Value& operator=(Value const& other) { return *this = other.Get(); }
    };

    template<Tag Access, uint64_t Shape>
    class Texture
    {
        Reference ref_;
    public:
        explicit Texture(Reference const& ref) : ref_(ref) {}
        Texture& operator=(castl::shared_ptr<GPUTexture> const& texture)
        {
            ref_.Object().SetImage(ref_.Key(), texture, 0);
            return *this;
        }
        void Set(ImageHandle const& image, GPUTextureView const& view)
        {
            ref_.Object().SetImage(ref_.Key(), image, view, 0);
        }
    };

    template<Tag Access, uint64_t Shape>
    class StructuredBuffer
    {
        Reference ref_;
    public:
        explicit StructuredBuffer(Reference const& ref) : ref_(ref) {}
        StructuredBuffer& operator=(castl::shared_ptr<GPUBuffer> const& buffer)
        {
            ref_.Object().SetBuffer(ref_.Key(), BufferHandle(buffer), 0);
            return *this;
        }
    };

    class Sampler
    {
        Reference ref_;
    public:
        explicit Sampler(Reference const& ref) : ref_(ref) {}
        Sampler& operator=(TextureSamplerDescriptor const& sampler)
        {
            ref_.Object().SetSampler(ref_.Key(), sampler, 0);
            return *this;
        }
    };
}
