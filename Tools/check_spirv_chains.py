"""Assemble nested resource probes and check the production lowering offline."""

import argparse
import hashlib
import itertools
import json
import math
from pathlib import Path
import subprocess

from shader_target_layouts import DEFAULT_BIN, check


def coordinates(shape):
    return list(itertools.product(*(range(size) for size in shape)))


def fixture(shape, stepped, mode):
    # Every fetch has a distinct destination in an ordinary nested data array.
    # The fields before and after it receive the two neighboring textures.
    dynamic = mode != "fixed"
    marked = mode == "nonuniform"
    count = math.prod(shape)
    lines = ["OpCapability Shader"]
    if dynamic:
        lines.append("OpCapability SampledImageArrayDynamicIndexing")
    if marked:
        lines += ["OpCapability ShaderNonUniform", "OpCapability SampledImageArrayNonUniformIndexing"]
    lines += [
        "OpMemoryModel Logical GLSL450",
        'OpEntryPoint GLCompute %main "main" %before %images %after %output' + (" %input" if dynamic else ""),
        "OpExecutionMode %main LocalSize 1 1 1",
    ]
    for slot, name in enumerate(("before", "images", "after", "output")):
        lines += [f"OpDecorate %{name} DescriptorSet 1", f"OpDecorate %{name} Binding {slot}"]
    lines.append("OpDecorate %block Block")
    for field, offset in enumerate((0, 16, 16 * (count + 1))):
        lines.append(f"OpMemberDecorate %block {field} Offset {offset}")
    rank = len(shape)
    for axis in range(rank):
        lines.append(f"OpDecorate %data{axis} ArrayStride {16 * math.prod(shape[axis + 1:])}")
    if marked:
        lines.append("OpDecorate %input BuiltIn GlobalInvocationId")
        for axis in range(rank):
            lines.append(f"OpDecorate %index{axis} NonUniform")
        for slot in range(2):
            lines += [f"OpDecorate %ptr{slot} NonUniform", f"OpDecorate %img{slot} NonUniform"]
    elif dynamic:
        lines.append("OpDecorate %params Block")
        for axis in range(rank):
            lines.append(f"OpMemberDecorate %params {axis} Offset {4 * axis}")
    lines += [
        "%void = OpTypeVoid",
        "%function = OpTypeFunction %void",
        "%u = OpTypeInt 32 0",
        "%s = OpTypeInt 32 1",
        "%f = OpTypeFloat 32",
        "%rgba = OpTypeVector %f 4",
        "%xy = OpTypeVector %u 2",
        "%zero = OpConstantNull %xy",
        "%image = OpTypeImage %f 2D 0 0 0 1 Unknown",
        "%single = OpTypePointer UniformConstant %image",
    ]
    lines += [f"%c{i} = OpConstant %u {i}" for i in range(max(shape) + 1)]
    resource, data = "%image", "%rgba"
    for axis in reversed(range(rank)):
        lines += [
            f"%array{axis} = OpTypeArray {resource} %c{shape[axis]}",
            f"%p{axis} = OpTypePointer UniformConstant %array{axis}",
            f"%data{axis} = OpTypeArray {data} %c{shape[axis]}",
        ]
        resource, data = f"%array{axis}", f"%data{axis}"
    lines += [
        "%block = OpTypeStruct %rgba %data0 %rgba",
        "%buffer = OpTypePointer StorageBuffer %block",
        "%pixel = OpTypePointer StorageBuffer %rgba",
        "%output = OpVariable %buffer StorageBuffer",
        "%before = OpVariable %single UniformConstant",
        "%images = OpVariable %p0 UniformConstant",
        "%after = OpVariable %single UniformConstant",
    ]
    if marked:
        lines += ["%xyz = OpTypeVector %u 3", "%source = OpTypePointer Input %xyz",
                  "%input = OpVariable %source Input"]
    elif dynamic:
        lines += ["%params = OpTypeStruct" + " %s" * rank, "%source = OpTypePointer PushConstant %params",
                  "%member = OpTypePointer PushConstant %s", "%input = OpVariable %source PushConstant"]
    lines += ["%main = OpFunction %void None %function", "%start = OpLabel"]
    if marked:
        lines.append("%invocation = OpLoad %xyz %input")
        lines += [f"%index{i} = OpCompositeExtract %u %invocation {i}" for i in range(rank)]
    elif dynamic:
        for i in range(rank):
            lines += [f"%field{i} = OpAccessChain %member %input %c{i}", f"%index{i} = OpLoad %s %field{i}"]

    def fetch(tag, pointer, destination):
        indices = " ".join(f"%c{x}" for x in destination)
        lines.extend([
            f"%img{tag} = OpLoad %image {pointer}",
            f"%value{tag} = OpImageFetch %rgba %img{tag} %zero Lod %c0",
            f"%dst{tag} = OpAccessChain %pixel %output {indices}",
            f"OpStore %dst{tag} %value{tag}",
        ])

    fetch("before", "%before", (0,))
    prefixes = {}
    for slot, coord in enumerate(coordinates(shape)[:2 if dynamic else count]):
        indices = [f"%c{x}" for x in coord]
        if dynamic:
            indices = [f"%index{i}" for i in range(rank)]
            if slot:  # A second leaf shares all but the last dynamic index.
                indices[-1] = "%c1"
        base = "%images"
        if stepped:
            for depth in range(1, rank):
                prefix = tuple(indices[:depth])
                if prefix not in prefixes:
                    name = f"%prefix{len(prefixes)}"
                    lines.append(f"{name} = OpAccessChain %p{depth} {base} {prefix[-1]}")
                    prefixes[prefix] = name
                base = prefixes[prefix]
            indices = indices[-1:]
        lines.append(f"%ptr{slot} = OpAccessChain %single {base} {' '.join(indices)}")
        fetch(slot, f"%ptr{slot}", (1, *coord))
    fetch("after", "%after", (2,))
    return "\n".join(lines + ["OpReturn", "OpFunctionEnd", ""])


class Module:
    """Read raw IDs, so neither debug names nor allocation order identify a use."""

    def __init__(self, path):
        self.defs = {}
        self.decorations = {}
        self.stores = []
        self.features = set()
        for line in path.read_text(encoding="utf8").splitlines():
            words = line.split()
            if not words or words[0] == ";":
                continue
            if words[0].startswith("%") and words[1] == "=":
                self.defs[words[0]] = words[2:]
            elif words[0] == "OpDecorate":
                self.decorations[words[1], words[2]] = words[3:]
            elif words[0] == "OpMemberDecorate":
                self.decorations[words[1], words[2], words[3]] = words[4:]
            elif words[0] == "OpStore":
                self.stores.append(words[1:3])
            elif words[0] in ("OpCapability", "OpExtension"):
                self.features.add(line.strip())

    def operands(self, ref, opcode):
        op, *args = self.defs[ref]
        check(op == opcode, f"{ref}: expected {opcode}, found {op} {args}")
        return args

    def constant(self, ref):
        if self.defs[ref][0] == "OpConstantNull":
            return 0
        return int(self.operands(ref, "OpConstant")[1])

    def variable(self, ref, storage):
        pointer, actual = self.operands(ref, "OpVariable")
        kind, target = self.operands(pointer, "OpTypePointer")
        check(actual == kind == storage, (ref, actual, kind))
        return target

    def layout(self, shape, lowered):
        bindings = {}
        for (ref, *kind), value in self.decorations.items():
            if kind == ["Binding"]:
                check(self.decorations[ref, "DescriptorSet"] == ["1"], ref)
                slot = int(value[0])
                check(slot not in bindings, (slot, ref))
                bindings[slot] = ref
        check(set(bindings) == set(range(4)), bindings)
        before, images, after, output = (bindings[i] for i in range(4))
        image = self.variable(images, "UniformConstant")
        for length in ((math.prod(shape),) if lowered else shape):
            image, size = self.operands(image, "OpTypeArray")
            check(self.constant(size) == length, (size, length))
        for ref in (image, self.variable(before, "UniformConstant"), self.variable(after, "UniformConstant")):
            scalar, *params = self.operands(ref, "OpTypeImage")
            check(self.operands(scalar, "OpTypeFloat") == ["32"] and
                  params == ["2D", "0", "0", "0", "1", "Unknown"], (ref, params))
        block = self.variable(output, "StorageBuffer")
        first, data, last = self.operands(block, "OpTypeStruct")
        for field, offset in enumerate((0, 16, 16 * (math.prod(shape) + 1))):
            check(self.decorations[block, str(field), "Offset"] == [str(offset)], (block, field))
        for axis, length in enumerate(shape):
            stride = 16 * math.prod(shape[axis + 1:])
            check(self.decorations[data, "ArrayStride"] == [str(stride)], (data, stride))
            data, size = self.operands(data, "OpTypeArray")
            check(self.constant(size) == length, (size, length))
        scalar, width = self.operands(data, "OpTypeVector")
        check(first == data == last and width == "4" and self.operands(scalar, "OpTypeFloat") == ["32"], block)
        return before, images, after, output

    def evaluate(self, ref, coord, marked):
        op, scalar, *args = self.defs[ref]
        check(self.operands(scalar, "OpTypeInt")[0] == "32", (ref, scalar))
        if op in ("OpConstant", "OpConstantNull"):
            return self.constant(ref)
        if op == "OpCompositeExtract":
            vector, axis = args
            source = self.operands(vector, "OpLoad")[1]
            check(marked and self.decorations[source, "BuiltIn"] == ["GlobalInvocationId"], source)
            check((ref, "NonUniform") in self.decorations, ref)
            return coord[int(axis)]
        if op == "OpLoad":
            _, source, field = self.operands(args[0], "OpAccessChain")
            params = self.variable(source, "PushConstant")
            axis = self.constant(field)
            check(not marked and self.decorations[params, str(axis), "Offset"] == [str(4 * axis)], field)
            return coord[axis]
        values = [self.evaluate(arg, coord, marked) for arg in args]
        if op in ("OpBitcast", "OpCopyObject"):
            return values[0]
        a, b = values
        if op == "OpIMul":
            return (a * b) & 0xffffffff
        if op == "OpIAdd":
            return (a + b) & 0xffffffff
        if op == "OpShiftLeftLogical":
            check(0 <= b < 32, (ref, b))
            return (a << b) & 0xffffffff
        raise ValueError(f"unsupported index expression {ref} {op} {args}")

    def verify(self, shape, stepped, mode, lowered):
        before, images, after, output = self.layout(shape, lowered)
        coords = coordinates(shape)
        dynamic = mode != "fixed"
        marked = mode == "nonuniform"
        leaves = coords[:2] if dynamic else coords
        expected = {(1, *coord) for coord in leaves} | {(0,), (2,)}
        slots = []
        prefixes = []
        for destination, value in self.stores:
            _, buffer, *path = self.operands(destination, "OpAccessChain")
            key = tuple(self.constant(x) for x in path)
            check(buffer == output and key in expected, (destination, buffer, key, expected))
            expected.remove(key)
            texture = self.operands(value, "OpImageFetch")[1]
            pointer = self.operands(texture, "OpLoad")[1]
            if key[0] != 1:
                check(pointer == (before if key[0] == 0 else after), (key, pointer))
                continue
            if marked:
                for ref in (pointer, texture):
                    check((ref, "NonUniform") in self.decorations, (key, ref))
            indices = []
            segments = []
            base = pointer
            while base != images:
                opcode, _, base, *part = self.defs[base]
                check(opcode in ("OpAccessChain", "OpInBoundsAccessChain"), (key, opcode))
                if not segments:
                    prefixes.append(base)
                indices = part + indices
                segments.append(len(part))
            if lowered:
                check(segments == [1], (key, segments))
            else:
                check(segments == ([1] * len(shape) if stepped else [len(shape)]), (key, segments))
            for coord in coords if dynamic else [key[1:]]:
                # The second dynamic leaf has a fixed last axis and shares the prefix.
                source = (*coord[:-1], 1) if dynamic and key[-1] else coord
                if dynamic:
                    actual = tuple(self.evaluate(i, coord, marked) for i in indices)
                else:
                    actual = tuple(self.constant(i) for i in indices)  # must be folded
                # itertools.product varies the last coordinate fastest. Its ordinal
                # gives the oracle independently of the compiler's arithmetic.
                ordinal = coords.index(source)
                check(actual == ((ordinal,) if lowered else source),
                      f"store {key}, input {coord}: {indices} gave {actual}, expected {source} -> {ordinal}")
                slots.append(dict(store=key, input=coord, source=source, indices=indices, actual=actual))
        check(not expected, f"missing output writes: {expected}")
        if stepped and not lowered:
            check(len(set(prefixes)) < len(prefixes), f"no shared prefix: {prefixes}")
        return slots


def run_case(binary, directory, shape, stepped, mode):
    directory.mkdir(parents=True, exist_ok=True)
    source = directory / "fixture.spvasm"
    source.write_text(fixture(shape, stepped, mode), encoding="utf8")
    raw, final = directory / "raw.spv", directory / "final.spv"
    env = ("--target-env", "vulkan1.3")
    with (directory / "commands.log").open("w", encoding="utf8") as log:
        def run(*command):
            print(subprocess.list2cmdline(command), file=log, flush=True)
            result = subprocess.run(command, cwd=binary.parent, capture_output=True, timeout=45)
            message = (result.stdout + result.stderr).decode("utf8", "replace")
            print(message, f"exit={result.returncode}", sep="\n", file=log, flush=True)
            check(result.returncode == 0, f"{directory.name}: {command} failed\n{message}")

        run("spirv-as", *env, source, "-o", raw)
        # The input intentionally violates Vulkan's nested descriptor rule.
        run("spirv-dis", "--raw-id", raw, "-o", raw.with_suffix(".spvasm"))
        original = Module(raw.with_suffix(".spvasm"))
        before = original.verify(shape, stepped, mode, False)
        run(binary, "--lower", raw, final)
        run("spirv-dis", "--raw-id", final, "-o", final.with_suffix(".spvasm"))
        run("spirv-val", *env, final)
        processed = Module(final.with_suffix(".spvasm"))
        check(original.features == processed.features, (original.features, processed.features))
        after = processed.verify(shape, stepped, mode, True)
        report = dict(shape=shape, stepped=stepped, mode=mode, features=sorted(original.features),
                      sha256={p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in (raw, final)},
                      before=before, after=after)
        (directory / "coordinates.json").write_text(json.dumps(report, indent=2), encoding="utf8")
        print(f"{directory.name} passed ({len(after)} comparisons + both neighbors)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--results", type=Path, required=True)
    args = parser.parse_args()
    binary = args.bin.resolve() / "ShaderSpirvProbe.exe"
    for shape in ((3, 4), (2, 3, 2)):
        for stepped in (False, True):
            for mode in ("fixed", "uniform", "nonuniform"):
                name = "-".join(("x".join(map(str, shape)), "stepped" if stepped else "full", mode))
                run_case(binary, args.results.resolve() / name, shape, stepped, mode)


if __name__ == "__main__":
    main()
