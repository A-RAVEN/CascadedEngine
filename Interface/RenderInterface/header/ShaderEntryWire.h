#pragma once
#include <Compiler.h>
#include <CodeGenSerialization.h>
#include <ShaderEntryValidation.h>
#include <cstring>

namespace graphics_backend::shader_library_detail
{
    using ShaderCompilerSlang::ShaderEntryUsage;
    using ShaderCompilerSlang::ShaderRangeUsage;
    using ShaderCompilerSlang::EntryUsageKind;

    // Only the library transport selects these CodeGen overloads via ADL.
    // Ordinary serialization (including the build cache) uses the actual fields.
    struct LibraryWire : std::vector<unsigned char>
    {
        using std::vector<unsigned char>::vector;
        static constexpr std::string_view tag = "CAEU0001";
        std::vector<unsigned char> extension;
        bool extended = false;
        mutable size_t cursor = 0, programs = 0;

        void Finish()
        {
            insert(end(), extension.begin(), extension.end());
            cacore::codegen::writer<LibraryWire>(*this).write(uint64_t(extension.size()));
            insert(end(), tag.begin(), tag.end());
        }

        void Split()
        {
            if (size() < 16 || std::memcmp(data() + size() - 8, tag.data(), 8))
                throw std::runtime_error("Invalid serialized shader library: missing shader membership footer");
            uint64_t length = 0;
            std::memcpy(&length, data() + size() - 16, sizeof(length));
            if (length > size() - 16) throw std::runtime_error("Invalid shader membership size");
            auto first = size() - 16 - size_t(length);
            extension.assign(begin() + first, end() - 16);
            resize(first);
            extended = true;
        }

        template<class Record>
        static constexpr uint32_t recordType = std::is_same_v<Record, ShaderEntryUsage> ? 1u : 2u;

        template<class Record>
        void Append(Record const& record)
        {
            cacore::codegen::writer<std::vector<unsigned char>> writer(extension);
            writer.write(uint64_t(size()));
            writer.write(recordType<Record>);
            cacore::codegen::CodeGenSerializer<Record>::serialize(record, extension);
        }

        template<class Record>
        bool Take(size_t position, Record& record) const
        {
            uint64_t offset = 0;
            uint32_t type = 0;
            cacore::codegen::reader_t<std::vector<unsigned char>> reader(extension, cursor);
            return reader.read(offset) && offset == position && reader.read(type) && type == recordType<Record>
                && cacore::codegen::CodeGenSerializer<Record>::deserialize(record, extension, cursor);
        }
    };

    inline uint32_t LegacyCoverage(size_t count)
    {
        return count >= 32 ? UINT32_MAX : (uint32_t{1} << count) - 1;
    }

    inline void cgWriteValue(cacore::codegen::writer<LibraryWire>& writer, ShaderEntryUsage const& usage)
    {
        writer.buffer().Append(usage);
        writer.write(LegacyCoverage(usage.count));
    }

    inline void cgWriteValue(cacore::codegen::writer<LibraryWire>& writer, ShaderRangeUsage const& ranges)
    {
        writer.buffer().Append(ranges);
    }

    inline bool cgReadValue(cacore::codegen::reader_t<LibraryWire>& reader, ShaderEntryUsage& usage)
    {
        auto const& wire = reader.buffer();
        auto position = reader.offset();
        uint32_t mask = 0;
        if (!reader.read(mask)) return false;
        if (wire.extended)
        {
            if (!wire.Take(position, usage) || mask != LegacyCoverage(usage.count)) return false;
            if (usage.kind == EntryUsageKind::Unbound) return !usage.count && usage.words.empty();
            return usage.kind != EntryUsageKind::Legacy && usage.Valid(wire.programs);
        }
        if (mask == UINT32_MAX || mask == LegacyCoverage(wire.programs))
            usage = ShaderEntryUsage::Conservative(wire.programs);
        else
        {
            usage = ShaderEntryUsage::Exact(wire.programs);
            usage.kind = EntryUsageKind::Legacy;
            if (usage.words.empty()) return false;
            usage.words.front() = mask;
        }
        return usage.Valid(wire.programs);
    }

    inline bool cgReadValue(cacore::codegen::reader_t<LibraryWire>& reader, ShaderRangeUsage& ranges)
    {
        auto const& wire = reader.buffer();
        return !wire.extended || wire.Take(reader.offset(), ranges);
    }
}
