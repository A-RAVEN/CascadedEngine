#pragma once
#include "ShaderTargetLayout.h"
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ShaderCompilerSlang::target_layout
{
    // Version 1 of the layout payload. All wire integers are little-endian
    // uint64, including lengths. The library version is independent.
    namespace wire
    {
        template<class T, class F>
        void Fields(T& record, F field)
        {
            using R = std::remove_const_t<T>;
#define CA_LAYOUT_FIELD(x) field(#x, record.x)
            if constexpr (std::is_same_v<R, Layout>)
            {
                CA_LAYOUT_FIELD(version); CA_LAYOUT_FIELD(target);
                CA_LAYOUT_FIELD(entries); CA_LAYOUT_FIELD(nodes);
            }
            else if constexpr (std::is_same_v<R, Node>)
            {
                CA_LAYOUT_FIELD(path); CA_LAYOUT_FIELD(name); CA_LAYOUT_FIELD(kind); CA_LAYOUT_FIELD(typeName);
                CA_LAYOUT_FIELD(scalar); CA_LAYOUT_FIELD(major); CA_LAYOUT_FIELD(resource); CA_LAYOUT_FIELD(access);
                CA_LAYOUT_FIELD(parent); CA_LAYOUT_FIELD(fieldRange);
                CA_LAYOUT_FIELD(rows); CA_LAYOUT_FIELD(columns); CA_LAYOUT_FIELD(length); CA_LAYOUT_FIELD(shape);
                CA_LAYOUT_FIELD(size); CA_LAYOUT_FIELD(alignment); CA_LAYOUT_FIELD(stride);
                CA_LAYOUT_FIELD(elementStride); CA_LAYOUT_FIELD(matrixStride);
                CA_LAYOUT_FIELD(offsets); CA_LAYOUT_FIELD(container); CA_LAYOUT_FIELD(ranges);
                CA_LAYOUT_FIELD(descriptors); CA_LAYOUT_FIELD(subobjects);
            }
            else if constexpr (std::is_same_v<R, Offset>)
            {
                CA_LAYOUT_FIELD(category); CA_LAYOUT_FIELD(index); CA_LAYOUT_FIELD(space);
                CA_LAYOUT_FIELD(count); CA_LAYOUT_FIELD(stride);
            }
            else if constexpr (std::is_same_v<R, Descriptor>)
            {
                CA_LAYOUT_FIELD(category); CA_LAYOUT_FIELD(set); CA_LAYOUT_FIELD(index);
                CA_LAYOUT_FIELD(space); CA_LAYOUT_FIELD(slot); CA_LAYOUT_FIELD(count); CA_LAYOUT_FIELD(type);
            }
            else if constexpr (std::is_same_v<R, Range>)
            {
                CA_LAYOUT_FIELD(type); CA_LAYOUT_FIELD(count); CA_LAYOUT_FIELD(set);
                CA_LAYOUT_FIELD(first); CA_LAYOUT_FIELD(descriptors);
            }
            else
            {
                static_assert(std::is_same_v<R, Subobject>);
                CA_LAYOUT_FIELD(range); CA_LAYOUT_FIELD(space); CA_LAYOUT_FIELD(offsets);
            }
#undef CA_LAYOUT_FIELD
        }

        using Bytes = std::vector<unsigned char>;
        struct Encoder
        {
            Bytes& bytes;

            void Write(Number n)
            {
                for (int i = 0; i < 8; ++i)
                    bytes.push_back(static_cast<unsigned char>(n >> (8 * i)));
            }
            void Write(std::string const& s)
            {
                Write(Number(s.size()));
                bytes.insert(bytes.end(), s.begin(), s.end());
            }
            template<class T> void Write(std::vector<T> const& array)
            {
                Write(Number(array.size()));
                for (auto const& item : array) Write(item);
            }
            template<class T> void Write(T const& record)
            {
                Fields(record, [&](auto, auto const& field) { Write(field); });
            }
        };

        struct Decoder
        {
            std::span<unsigned char const> bytes;

            Number Integer()
            {
                if (bytes.size() < 8) throw std::runtime_error("Truncated layout number");
                Number n = 0;
                for (int i = 0; i < 8; ++i) n |= Number(bytes[i]) << (8 * i);
                bytes = bytes.subspan(8);
                return n;
            }
            Number Count()
            {
                auto n = Integer();
                // Every element, even the empty string, has at least one wire integer.
                if (n > bytes.size() / 8) throw std::runtime_error("Invalid layout count");
                return n;
            }
            void Read(Number& x) { x = Integer(); }
            void Read(std::string& s)
            {
                auto n = Integer();
                if (n > bytes.size()) throw std::runtime_error("Truncated layout string");
                s.assign(reinterpret_cast<char const*>(bytes.data()), n);
                bytes = bytes.subspan(n);
            }
            template<class T> void Read(std::vector<T>& array)
            {
                for (auto n = Count(); n; --n) Read(array.emplace_back());
            }
            template<class T> void Read(T& record)
            {
                Fields(record, [&](auto, auto& field) { Read(field); });
            }
        };
    }

    inline void AppendLayouts(wire::Bytes& bytes, Modules const& modules)
    {
        auto start = bytes.size();
        wire::Encoder out{bytes};
        out.Write(Number(modules.size()));
        for (auto const& [key, value] : modules)
        {
            out.Write(key);
            out.Write(value);
        }
        out.Write(Number(bytes.size() - start));
        constexpr std::string_view tag = "CALT0001";
        bytes.insert(bytes.end(), tag.begin(), tag.end());
    }

    inline Modules DecodeLayouts(std::span<unsigned char const> bytes)
    {
        if (bytes.size() < 24 ||
            std::string_view(reinterpret_cast<char const*>(bytes.data() + bytes.size() - 8), 8) != "CALT0001")
            throw std::runtime_error("Missing shader layout footer");
        wire::Decoder footer{bytes.last(16)};
        if (footer.Integer() != bytes.size() - 16) throw std::runtime_error("Invalid shader layout length");
        wire::Decoder in{bytes.first(bytes.size() - 16)};
        Modules result;
        for (auto n = in.Count(); n; --n)
        {
            std::string key;
            in.Read(key);
            auto [it, added] = result.try_emplace(key);
            if (!added) throw std::runtime_error("Duplicate shader layout module " + key);
            try { in.Read(it->second); }
            catch (std::exception const& e) { throw std::runtime_error(key + ": " + e.what()); }
        }
        if (!in.bytes.empty()) throw std::runtime_error("Trailing bytes in shader layouts");
        return result;
    }
}
