#pragma once
#include <ShaderTargetLayoutCodec.h>

namespace layout_json
{
    using namespace ShaderCompilerSlang::target_layout;
    class Writer
    {
        std::string output;

        void Write(std::string_view text)
        {
            constexpr char hex[] = "0123456789abcdef";
            output += '"';
            for (unsigned char b : text)
            {
                if (b < 32)
                {
                    output += "\\u00";
                    output += hex[b >> 4];
                    output += hex[b & 15];
                }
                else
                {
                    if (b == '"' || b == '\\') output += '\\';
                    output += char(b);
                }
            }
            output += '"';
        }
        void Write(std::string const& s) { Write(std::string_view(s)); }
        void Write(Number n) { output += n == missing ? "null" : std::to_string(n); }
        template<class T> void Write(std::vector<T> const& array)
        {
            output += '[';
            bool first = true;
            for (auto const& item : array)
            {
                if (!std::exchange(first, false)) output += ',';
                Write(item);
            }
            output += ']';
        }
        template<class T> void Write(T const& record)
        {
            output += '{';
            bool first = true;
            wire::Fields(record, [&](std::string_view key, auto const& field) {
                if (!std::exchange(first, false)) output += ',';
                Write(key);
                output += ':';
                Write(field);
            });
            output += '}';
        }
    public:
        std::string Quote(std::string const& text)
        {
            Write(text);
            return std::move(output);
        }
        std::string Encode(Layout const& layout)
        {
            Write(layout);
            return std::move(output);
        }
    };
}
