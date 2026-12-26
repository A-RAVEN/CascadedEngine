#pragma once
#include "ShaderLibraryMount.h"
#include "ShaderResourceHandle.h"
#include "TextureSampler.h"
#include <array>
#include <cstring>
#include <functional>
#include <span>
#include <type_traits>
#include <variant>

namespace graphics_backend
{
    class GPUGraph;
    using ShaderChildSnapshot = std::function<castl::shared_ptr<ShaderStruct>(castl::shared_ptr<ShaderStruct> const&)>;
    struct float3;
    namespace shader_layout = ShaderCompilerSlang::target_layout;

    // A value's shader meaning is established before passing its bytes across a boundary.
    struct ShaderValueType
    {
        std::string_view scalar;
        uint32_t columns;
        template<class T>
        static constexpr ShaderValueType Of()
        {
            if constexpr (std::is_same_v<T, float>) return {"float32", 1};
            else if constexpr (std::is_same_v<T, uint32_t>) return {"uint32", 1};
            else if constexpr (std::is_same_v<T, int32_t>) return {"int32", 1};
            else if constexpr (std::is_same_v<T, double>) return {"float64", 1};
            else if constexpr (std::is_same_v<T, float3>) return {"float32", 3};
            else if constexpr (requires { typename T::value_type; T::length(); } &&
                requires(T v) { v.x; v.y; })
                return {Of<typename T::value_type>().scalar, T::length()};
            else if constexpr (requires { std::tuple_size<T>::value; typename T::value_type; })
                return {Of<typename T::value_type>().scalar, std::tuple_size<T>::value};
            else return {"unsupported", 0};
        }
    };

    class ShaderParameters
    {
        using Node = shader_layout::Node;
        using Number = shader_layout::Number;
        struct Storage;
        struct ImageBinding { ImageHandle image; GPUTextureView view; };
        struct Slot
        {
            Number node = shader_layout::missing;
            std::variant<std::monostate, BufferHandle, ImageBinding, TextureSamplerDescriptor,
                std::shared_ptr<Storage>> value;
        };
        struct Storage
        {
            std::vector<unsigned char> bytes;
            std::vector<std::vector<Slot>> ranges;
            explicit Storage(Node const& root);
        };
    public:
        class Cursor
        {
            friend class ShaderParameters;
            friend class ShaderBindingPlanBuilder;
            Cursor FieldAt(size_t ordinal) const;
            ShaderParameters* object;
            Storage* store;
            Number node, offset, range, index;
            // Keep an explicitly linked child alive for cursors into that child.
            std::shared_ptr<ShaderStruct> pinned;
            Number revision;
            Cursor Next(Number child, Number byteOffset, Number firstRange, Number element) const;

            Cursor(ShaderParameters* object, Storage* store, Number node, Number offset, Number range, Number index);
            Cursor Descend() const;
            std::pair<Number, Number> Component(std::string_view scalar, Number component) const;
            Slot& Resource() const;
            void Write(ShaderValueType type, void const* data, size_t size) const;
            void Check(ShaderValueType type, size_t size) const;
            [[noreturn]] void Fail(std::string const& reason) const;
        public:
            Node const& Type() const;
            ShaderLayoutRef Layout() const;
            Number Offset() const { return offset; }
            Number Range() const { return range; }
            Number Index() const { return index; }
            Cursor Field(std::string_view name) const;
            Cursor Element(Number i) const;
            template<class T> void Set(T const& value) const { Write(ShaderValueType::Of<T>(), &value, sizeof(T)); }
            template<class T> T Read() const
            {
                static_assert(std::is_trivially_copyable_v<T>);
                Check(ShaderValueType::Of<T>(), sizeof(T));
                T result;
                std::memcpy(&result, store->bytes.data() + offset, sizeof(T));
                return result;
            }
            void WriteLogical(std::string_view scalar, void const* data, Number size) const;
            Number ReadLogical(std::string_view scalar, Number component) const;
            void SetBuffer(BufferHandle const& buffer) const;
            void SetImage(ImageHandle const& image, GPUTextureView const& view) const;
            void SetSampler(TextureSamplerDescriptor const& sampler) const;
            BufferHandle const& Buffer() const;
            ImageHandle const& Image() const;
            GPUTextureView const& View() const;
            TextureSamplerDescriptor const& Sampler() const;
            std::span<unsigned char const> Bytes() const;
            bool Assigned() const;
        };

        ShaderParameters(void const* owner, ShaderLayoutRef layout, bool supportsVolumeViews = false);
        ShaderParameters(void const* owner, ShaderLayoutRef layout, bool supportsVolumeViews, bool supportsSlicedVolumeUAVViews);
        ShaderParameters(ShaderParameters const&) = delete;
        ShaderParameters& operator=(ShaderParameters const&) = delete;
        ShaderParameters(ShaderParameters&&) = delete;
        ShaderParameters& operator=(ShaderParameters&&) = delete;
        ShaderLayoutRef const& Layout() const { return layout_; }
        Cursor Root() { return {this, &storage_, layout_.node, 0, 0, 0}; }
        Cursor Field(std::string_view name, Number index = 0);
        void ValidateResources(GPUGraph const& graph) const;
        void CheckUse(ShaderLayoutRef const& usage) const;
    private:
        friend class ShaderStruct;
        friend class ShaderBindingPlanBuilder;
        std::unique_ptr<ShaderParameters> Snapshot(ShaderChildSnapshot const& capture) const;
        void RequireMutable() const;
        void SetChild(Cursor const& destination, std::shared_ptr<ShaderStruct> const& block);
        void const* owner_;
        bool supportsVolumeViews_;
        bool supportsSlicedVolumeUAVViews_;
        ShaderLayoutRef layout_;
        struct Child
        {
            Storage* store;
            Number node, offset, index;
            std::shared_ptr<ShaderStruct> block;
        };
        Number revision_ = 0;
        bool frozen_ = false;
        std::vector<Child> links_;
        Storage storage_;
        std::vector<std::vector<Number>> children_;
    };
}
