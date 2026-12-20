#include "ShaderSpirv.h"
#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.hpp>
#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace shader_spirv
{
namespace
{
    using Words = std::vector<uint32_t>;
    using namespace spv;

    Words Decode(std::span<const uint8_t> input)
    {
        if (input.size() < 20 || input.size() % 4)
            throw std::runtime_error("Invalid SPIR-V word count");
        Words words(input.size()/4);
        std::memcpy(words.data(), input.data(), input.size());
        if (words[0] != MagicNumber || !words[3]) throw std::runtime_error("Invalid SPIR-V header");
        return words;
    }

    // Nearly all modules have no nested descriptor arrays. Avoid allocating
    // per-instruction IR for them. Array element types precede their uses.
    bool HasNestedArray(Words const& words)
    {
        std::unordered_set<uint32_t> arrays;
        for (size_t i = 5; i < words.size();)
        {
            auto length = words[i] >> 16;
            if (!length || length > words.size() - i) throw std::runtime_error("Invalid SPIR-V instruction size");
            if ((words[i] & 0xffffu) == OpTypeArray && length == 4)
            {
                if (arrays.contains(words[i+2])) return true;
                arrays.insert(words[i+1]);
            }
            i += length;
        }
        return false;
    }

    void Emit(Words& dst, Op op, std::initializer_list<uint32_t> args)
    {
        dst.push_back(uint32_t((args.size()+1) << 16) | uint32_t(op));
        dst.insert(dst.end(), args);
    }

    struct Instruction
    {
        Op op;
        uint32_t id, type;
        Words words, uses;
        Words before;
        bool removed = false;
    };

    struct Array
    {
        uint32_t pointer, element, integer;
        Words shape;
    };

    // Prefix is the linear index within the leading dimensions already
    // consumed. It can be used by more than one child access chain.
    struct Path
    {
        uint32_t variable, prefix = 0;
        size_t depth = 0;
        bool nonUniform = false;
        bool inBounds = true;
    };

    class Module
    {
        std::vector<Instruction> instructions;
        std::unordered_map<uint32_t, size_t> definitions;
        std::unordered_map<uint32_t, Array> arrays;
        std::unordered_map<uint32_t, Path> paths;
        std::unordered_set<uint32_t> marked, debugSets;
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> constants;
        uint32_t next;
        uint32_t integers[2]{};

        uint32_t Integer(uint32_t sign)
        {
            auto& type = integers[sign];
            if (!type)
            {
                type = NewId();
                Emit(globals, OpTypeInt, {type, 32, sign});
            }
            return type;
        }
        Words annotations, globals;

        [[noreturn]] static void Fail(uint32_t id, std::string why)
        {
            throw std::runtime_error("SPIR-V resource %" + std::to_string(id) + ": " + why);
        }

        uint32_t NewId()
        {
            if (next >= 0x3fffff) Fail(next, "ID space exhausted");
            return next++;
        }

        Instruction const& Lookup(uint32_t id) const
        {
            auto found = definitions.find(id);
            if (found == definitions.end()) Fail(id, "missing definition");
            return instructions[found->second];
        }

        std::optional<uint32_t> Literal(uint32_t id) const
        {
            auto const& inst = Lookup(id);
            if (inst.op == OpConstantNull) return 0;
            if (inst.op == OpConstant)
            {
                if (inst.words.size() == 4 || (inst.words.size() == 5 && inst.words[4] == 0)) return inst.words[3];
                Fail(id, "descriptor index exceeds 32-bit range");
            }
            return {};
        }

        uint32_t Constant(uint32_t type, uint32_t value)
        {
            auto [it, inserted] = constants.emplace(std::pair{type, value}, 0u);
            if (inserted)
            {
                it->second = NewId();
                Emit(globals, OpConstant, {type, it->second, value});
            }
            return it->second;
        }

        void Mark(uint32_t id)
        {
            if (marked.insert(id).second)
                Emit(annotations, OpDecorate, {id, DecorationNonUniform});
        }

        // Only alter the variable's pointer. Never mutate a type shared
        // with an ordinary array, another descriptor, or a debug description.
        void FlattenVariable(Instruction& inst)
        {
            auto const& pointer = Lookup(inst.type);
            if (pointer.op != OpTypePointer || pointer.words.at(2) != StorageClassUniformConstant) return;
            auto type = pointer.words.at(3);
            auto const& outer = Lookup(type);
            if (outer.op != OpTypeArray || Lookup(outer.words.at(2)).op != OpTypeArray) return;
            Array array{};
            uint32_t count = 1;
            while (Lookup(type).op == OpTypeArray)
            {
                auto const& t = Lookup(type);
                auto length = t.words.at(3);
                auto size = Literal(length);
                auto scalar = Lookup(length).type;
                if (!size || !*size || Lookup(scalar).op != OpTypeInt || Lookup(scalar).words.at(2) != 32 ||
                    *size > INT32_MAX/count || array.shape.size() >= 64)
                    Fail(inst.id, "unsupported or overflowing descriptor array dimension");
                count *= *size;
                array.shape.push_back(*size);
                array.integer = scalar;
                type = t.words.at(2);
            }
            auto kind = Lookup(type).op;
            if (kind != OpTypeImage && kind != OpTypeSampler && kind != OpTypeSampledImage &&
                kind != OpTypeAccelerationStructureKHR)
                Fail(inst.id, "unsupported nested descriptor element");
            if (inst.words.size() != 4) Fail(inst.id, "nested descriptor initializer");
            array.element = type;
            auto sizeId = NewId(), flat = NewId();
            array.pointer = NewId();
            Emit(inst.before, OpConstant, {array.integer, sizeId, count});
            Emit(inst.before, OpTypeArray, {flat, type, sizeId});
            Emit(inst.before, OpTypePointer, {array.pointer, StorageClassUniformConstant, flat});
            inst.words[1] = array.pointer;
            paths.emplace(inst.id, Path{inst.id, 0, 0, marked.contains(inst.id)});
            arrays.emplace(inst.id, std::move(array));
        }

        // Keep one expression per prefix. Fold complete constant paths to
        // OpConstant, so a static subscript never needs dynamic indexing.
        struct Value
        {
            uint32_t id;
            std::optional<uint32_t> literal;
        };
        std::unordered_map<uint32_t, Value> prefixes;

        void RewriteChain(Instruction& inst, Path path)
        {
            auto const& array = arrays.at(path.variable);
            auto type = array.integer;
            auto& w = inst.words;
            if (w.size() <= 4 || path.depth + w.size() - 4 > array.shape.size())
                Fail(inst.id, "wrong descriptor index rank");
            path.inBounds &= inst.op == OpInBoundsAccessChain;
            path.nonUniform |= marked.contains(inst.id);
            Value offset = path.depth ? prefixes.at(path.prefix) : Value{0, 0u};
            for (size_t i = 4; i < w.size(); ++i)
            {
                auto index = w[i];
                auto width = array.shape[path.depth++];
                auto integer = Lookup(index).type;
                auto const& numeric = Lookup(integer);
                if (numeric.op != OpTypeInt) Fail(index, "expected integer index");
                auto value = Literal(index);
                if (value && *value >= width) Fail(index, "descriptor index outside declared range");
                path.nonUniform |= marked.contains(index);
                if (offset.literal && value)
                {
                    offset = {0, *offset.literal * width + *value};
                    continue;
                }
                if (value) index = Constant(type, *value);
                else if (integer != type)
                {
                    if (numeric.words.at(2) != 32)
                    {
                        auto sign = numeric.words.at(3) != 0;
                        integer = Integer(sign);
                        auto converted = NewId();
                        Emit(inst.before, sign ? OpSConvert : OpUConvert, {integer, converted, index});
                        index = converted;
                    }
                    if (integer != type)
                    {
                        auto converted = NewId();
                        Emit(inst.before, OpBitcast, {type, converted, index});
                        index = converted;
                    }
                }
                if (offset.literal && !*offset.literal) offset = {index, {}};
                else
                {
                    uint32_t row;
                    if (offset.literal) row = Constant(type, *offset.literal * width);
                    else
                    {
                        row = NewId();
                        Emit(inst.before, OpIMul, {type, row, offset.id, Constant(type, width)});
                    }
                    auto sum = NewId();
                    Emit(inst.before, OpIAdd, {type, sum, row, index});
                    offset = {sum, {}};
                }
            }
            if (path.depth < array.shape.size())
            {
                path.prefix = inst.id;
                prefixes.emplace(inst.id, offset);
                paths.emplace(inst.id, path);
                inst.removed = true;
                return;
            }
            auto const& ptr = Lookup(inst.type);
            if (ptr.op != OpTypePointer || ptr.words.at(3) != array.element)
                Fail(inst.id, "incompatible descriptor pointer type");
            uint32_t finalIndex = offset.literal ? Constant(type, *offset.literal) : offset.id;
            if (path.nonUniform)
            {
                Mark(inst.id);
                // Never change the decoration of a shared constant.
                if (!offset.literal) Mark(finalIndex);
            }
            w.clear();
            Emit(w, path.inBounds ? OpInBoundsAccessChain : OpAccessChain,
                {inst.type, inst.id, path.variable, finalIndex});
        }

    public:
        explicit Module(Words const& code) : next(code[3])
        {
            // Use the grammar to distinguish literal operands from uses of a
            // pointer ID. A coincidental integer must not invalidate a chain.
            spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_3);
            auto read = [&](const spv_parsed_instruction_t& in) -> spv_result_t {
                if (in.result_id && (in.result_id >= next ||
                    !definitions.emplace(in.result_id, instructions.size()).second))
                    return SPV_ERROR_INVALID_ID;
                auto& inst = instructions.emplace_back(Instruction{Op(in.opcode), in.result_id, in.type_id});
                inst.words.assign(in.words, in.words + in.num_words);
                for (unsigned i = 0; i < in.num_operands; ++i)
                {
                    auto const& operand = in.operands[i];
                    if (operand.type == SPV_OPERAND_TYPE_ID)
                        inst.uses.push_back(in.words[operand.offset]);
                }
                if (inst.op == OpTypeInt && inst.words[2] == 32 && inst.words[3] <= 1)
                    integers[inst.words[3]] = in.result_id;
                if (inst.op == OpExtInstImport &&
                    std::string_view(reinterpret_cast<char const*>(in.words + 2)).starts_with("NonSemantic.Shader.DebugInfo."))
                    debugSets.insert(in.result_id);
                if (inst.op == OpDecorate && inst.words[2] == DecorationNonUniform)
                    marked.insert(inst.words[1]);
                return SPV_SUCCESS;
            };
            std::string error;
            tools.SetMessageConsumer([&](auto, auto, auto const&, char const* message) { error = message; });
            if (!tools.Parse(code, [](auto, auto const&) { return SPV_SUCCESS; }, read)) throw std::runtime_error("Cannot parse SPIR-V: " + error);
        }

        Words Rewrite(Words code)
        {
            for (auto& inst : instructions)
                if (inst.op == OpVariable && inst.words.at(3) == StorageClassUniformConstant)
                    FlattenVariable(inst);
            if (arrays.empty()) return code;
            for (auto& inst : instructions)
            {
                if (inst.op != OpAccessChain && inst.op != OpInBoundsAccessChain) continue;
                auto found = paths.find(inst.words.at(3));
                if (found != paths.end()) RewriteChain(inst, found->second);
            }
            Words result(code.begin(), code.begin() + 5);
            result[3] = next;
            auto append = [&](Words const& words) { result.insert(result.end(), words.begin(), words.end()); };
            for (auto& inst : instructions)
            {
                for (auto id : inst.uses)
                {
                    auto path = paths.find(id);
                    if (path == paths.end()) continue;
                    bool root = path->second.depth == 0;
                    if (inst.op == OpAccessChain || inst.op == OpInBoundsAccessChain) continue;
                    if (inst.op == OpName || (inst.op == OpDecorate && inst.words.at(2) == DecorationNonUniform))
                    {
                        if (!root) inst.removed = true;
                        continue;
                    }
                    if (root && (inst.op == OpEntryPoint || inst.op == OpDecorate ||
                        inst.op == OpDecorateId || inst.op == OpGroupDecorate ||
                        (inst.op == OpExtInst && debugSets.contains(inst.words.at(3))))) continue;
                    Fail(id, "unsupported nested descriptor pointer use in opcode " + std::to_string(inst.op));
                }
                if (!annotations.empty() && inst.op >= OpTypeVoid && inst.op <= OpTypeForwardPointer)
                {
                    append(annotations);
                    annotations.clear();
                }
                if (!globals.empty() && inst.op == OpFunction)
                {
                    append(globals);
                    globals.clear();
                }
                append(inst.before);
                if (!inst.removed) append(inst.words);
            }
            if (!globals.empty() || !annotations.empty()) Fail(0, "missing module sections");
            return result;
        }
    };
}

std::vector<uint8_t> Lower(std::span<const uint8_t> input)
{
    auto words = Decode(input);
    if (!HasNestedArray(words)) return {input.begin(), input.end()};
    Module module(words);
    auto result = module.Rewrite(std::move(words));
    auto* begin = reinterpret_cast<uint8_t const*>(result.data());
    return {begin, begin + result.size()*4};
}

void Validate(std::span<const uint8_t> code)
{
    auto words = Decode(code);
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_3);
    std::string error;
    tools.SetMessageConsumer([&](auto, auto, auto const& position, char const* message) {
        error += "instruction " + std::to_string(position.index) + ": " + message + "\n";
    });
    if (!tools.Validate(words)) throw std::runtime_error("Vulkan 1.3 validation failed: " + error);
}
}
