#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <limits>

namespace ShaderCompilerSlang::target_layout
{
    using Number = std::uint64_t;
    inline constexpr Number missing = (std::numeric_limits<Number>::max)();

    // All offsets are relative to the immediately enclosing node, not global
    // register numbers. A missing coordinate is distinct from coordinate zero.
    struct Offset
    {
        std::string category;
        Number index = missing, space = missing, count = missing, stride = missing;
    };
    struct Descriptor
    {
        std::string category;
        Number set = missing, index = missing, space = missing, slot = missing, count = missing, type = missing;
    };
    struct Range
    {
        Number type = missing, count = missing, set = missing, first = missing, descriptors = 0;
    };
    struct Subobject
    {
        Number range = missing, space = missing;
        std::vector<Offset> offsets;
    };
    struct Node
    {
        std::string path, name, kind, typeName, scalar, major, resource, access;
        Number parent = missing, fieldRange = missing;
        Number rows = missing, columns = missing, length = missing, shape = missing;
        Number size = missing, alignment = missing, stride = missing;
        Number elementStride = missing, matrixStride = missing;
        std::vector<Offset> offsets, container;
        std::vector<Range> ranges;
        std::vector<Descriptor> descriptors;
        std::vector<Subobject> subobjects;
    };
    struct Layout
    {
        Number version = 1;
        std::string target;
        std::vector<std::string> entries;
        std::vector<Node> nodes; // Parent precedes children. Array elements are described once.
    };
    using Modules = std::map<std::string, Layout>;
}
