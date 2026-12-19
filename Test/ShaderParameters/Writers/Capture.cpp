#include <TypedShader.h>
#include <fstream>
#include <vector>
#include "Records.g.h"

template<class T, class Writer>
void capture(char const* path, std::array<T, 2> const& records, size_t stride, Writer write)
{
    std::vector<unsigned char> bytes(13 + 2 * stride + 17, 0xa5);
    auto view = std::span(bytes).subspan(13, 2 * stride);
    for (int delta : {-1, 1})
    {
        try
        {
            write(records, std::span(bytes).subspan(13, 2 * stride + delta));
            throw std::runtime_error("Incorrect destination size accepted");
        }
        catch (std::length_error const&) {}
        if (!std::all_of(bytes.begin(), bytes.end(), [](auto b) { return b == 0xa5; }))
            throw std::runtime_error("Wrote on size error");
    }
    write(std::span<T const>{}, view.first(0));
    write(records, view);
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
}

int main()
{
#include "Cases.g.inl"
}
