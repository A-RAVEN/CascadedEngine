"""Project selected record declarations into typed writers and native factory replay."""
from hashlib import sha256
import json
from pathlib import Path
import re

HERE = Path(__file__).parent
HEADER = 'Interface/RenderInterface/header/GPUGraph.h'
RECORDS = ('GraphicsClearValue', 'AttachmentConfig', 'DrawCall', 'DrawCallBatch', 'RenderPass',
           'ComputeDispatch', 'ComputeBatch')
ROOTS = {'RenderPass': 'Rast', 'ComputeBatch': 'Comp'}
OWNED_CHILDREN = {
    ('DrawCallBatch', 'DrawCall', ('const graphics_backend::DrawCall &',)),
    ('RenderPass', 'DrawCall', ('const graphics_backend::DrawCallBatch &',)),
    ('RenderPass', 'Batch', ('const graphics_backend::DrawCallBatch &',)),
}
DESCRIPTORS = ('ShaderInfo', 'CPipelineStateObject', 'InputAssemblyStates', 'VertexInputsDescriptor', 'ViewRectData')
HANDLES = ('ImageHandle', 'BufferHandle')
ENUMS = ('EIndexBufferType', 'EAttachmentLoadOp', 'EAttachmentStoreOp')
SCALARS = {'uint32_t': 'uint', 'int': 'int', 'float': 'float', 'bool': 'bool'}
MANAGED = {**SCALARS, 'cacore::NameHash': 'string', 'castl::string_view': 'string',
           'castl::shared_ptr<ShaderStruct>': 'ShaderStruct', 'ShaderStructDic': 'IReadOnlyDictionary<string, ShaderStruct>',
           'castl::vector<ImageHandle>': 'ImageHandle[]', 'cacore::HashObj<VertexInputsDescriptor>': 'VertexInputsDescriptor'}


def qualified(name):
    return ('graphics_backend::' if name in (*RECORDS[1:], 'ViewRectData') else '') + name


def options():
    for option, names in [('--record-type', RECORDS), ('--record-root', ROOTS)]:
        for name in names:
            yield option
            yield qualified(name)


def tag(key):
    return int.from_bytes(sha256(key.encode()).digest()[:4], 'little')


def channel_model(directory, handle):
    expected = 'graphics_backend::' + handle
    path = directory / (expected.replace('::', '__') + '.channels.json')
    model = json.loads(path.read_text('utf8'))
    if model['type'] != expected or type(model['guarded']) is not bool:
        raise ValueError(f'inconsistent channel identity in {path}')
    seen, targets = set(), set()
    for channel in model['channels']:
        kind, role, target = channel['id'], channel['role'], channel['target']
        if type(kind) is not int or not 0 <= kind <= 0xffffffff or kind in seen:
            raise ValueError(f'invalid channel number in {path}: {channel}')
        if (role not in ('Name', 'Object', 'Invalid') or
                (role == 'Invalid') != (target == '') or
                (target if role == 'Object' else role) in targets):
            raise ValueError(f'invalid channel payload in {path}: {channel}')
        targets.add(target if role == 'Object' else role)
        seen.add(kind)
    if not targets - {'Invalid'}:
        raise ValueError(f'missing resource channels in {path}')
    return model


def resource_reader(handle, model):
    branches = []
    for channel in model['channels']:
        kind, role, target = channel['id'], channel['role'], channel['target']
        if role == 'Invalid':
            continue  # optional record fields only, never a graph argument
        if role == 'Object':
            construct = f'''if (!name.empty()) return 13u;
                auto ptr = object<{target}>(token, "{target}", "{handle}");
                if (!ptr) return 12u;
                value = {handle}(ptr);'''
        else:
            construct = f'''if (token || name.empty()) return 13u;
                value = {handle}({target}(name));'''
        branches.append(f'''            if (kind == {kind}u)
            {{
                {construct}
                return 0u;
            }}''')
    return f'''        uint32_t resource({handle}& value)
        {{
            uint32_t kind;
            uint64_t token;
            castl::string name;
            if (!read(kind) || !read(token) || !text(name)) return 4u;
{chr(10).join(branches)}
            return 13u;
        }}
'''


def resource_writer(handle, model):
    checks = []
    for channel in model['channels']:
        if channel['role'] == 'Invalid':
            continue
        payload = ('token != 0 && name.Length == 0' if channel['role'] == 'Object'
                   else 'token == 0 && name.Length != 0')
        checks.append(f"(value.Kind == {channel['id']}u && {payload})")
    valid = ' ||\n                  '.join(checks)
    access = 'value.Access?.Invoke("Record");\n            ' if model['guarded'] else ''
    token = 'RawHandle' if model['guarded'] else 'Handle'
    retain = ('if (value.Access != null || value.Owner != null) Retain(value);'
              if model['guarded'] else 'if (value.Owner != null) Retain(value.Owner);')
    return f'''        internal void Put({handle} value)
        {{
            ArgumentNullException.ThrowIfNull(value);
            {access}ulong token = value.{token};
            string name = value.Name ?? string.Empty;
            if (!({valid}))
                throw new ArgumentException($"Invalid {handle} channel {{value.Kind}} or payload", nameof(value));
            Put(value.Kind);
            Token(token);
            Put(name);
            {retain}
        }}'''


def literal(arg):
    text = arg['default'].replace(' ', '')
    if re.fullmatch(r'(?:true|false|\d+[uU]?|\d+\.\d+[fF]|E\w+::\w+)', text):
        return text.replace('::', '.')
    return ''


def variants(args):
    # Complex defaults are omitted at the C++ call site, never evaluated in C#.
    while True:
        defaults = [''] * len(args)
        for i in reversed(range(len(args))):
            if not literal(args[i]):
                break
            defaults[i] = ' = ' + literal(args[i])
        yield list(zip(args, defaults))
        complex_args = [i for i, arg in enumerate(args) if arg['default'] and not literal(arg)]
        if not complex_args:
            break
        args = args[:complex_args[-1]]


def parameter(arg, index, enums):
    native = arg['type'].removeprefix('const ').removesuffix(' &')
    name = '@' + arg['name']
    local = 'a' + str(index)
    surface = MANAGED.get(native, native)
    put = f'w.Put({name});'
    decl = f'{native} {local}{{}};'
    get = f'if (!r.read({local})) return 4u;'
    expr = local
    if surface in RECORDS:
        batch = 'true' if surface == 'DrawCallBatch' else 'false'
        draw = 'true' if surface in ('DrawCall', 'ComputeDispatch') else 'false'
        put = f'w.Child({name}.Buffer, {batch}, {draw});'
        get = f'if (auto code = child<Policy>(r, {local})) return code;'
    elif surface in DESCRIPTORS:
        put = f'w.Put({surface}Codec.Serialize({name}));'
        decl = f'{surface} {local}{{}};'
        get = f'if (auto code = r.descriptor({local})) return code;'
        if surface == 'VertexInputsDescriptor':
            expr = f'cacore::HashObj<VertexInputsDescriptor>({local})'
    elif surface == 'string':
        decl = f'castl::string {local};'
        get = f'if (!r.text({local})) return 4u;'
        expr = f'{native}({local})'
    elif native in ENUMS:
        put = f'w.Put((uint){name});'
        decl = f'uint32_t {local};'
        condition = ' && '.join(f'{local} != {v}u' for v in enums[native])
        get += f' if ({condition}) return 4u;'
        expr = f'static_cast<{native}>({local})'
    elif native == 'bool':
        decl = f'uint32_t {local};'
        get += f' if ({local} > 1u) return 4u;'
        expr = f'({local} != 0)'
    elif native not in SCALARS:
        reader = 'resource' if surface in HANDLES else {'ImageHandle[]': 'images',
                  'ShaderStruct': 'shader', 'IReadOnlyDictionary<string, ShaderStruct>': 'dictionary'}.get(surface)
        if not reader:
            raise ValueError(f'unsupported recording parameter {arg}')
        get = f'if (auto code = r.{reader}({local})) return code;'
    return surface + ' ' + name, put, decl + ' ' + get, expr


def scan_case(owner, method, args, opcode, first):
    """Mirror the wire shapes needed by the batch and draw cursors only."""
    checks, effects = [], []
    if owner == 'DrawCall':
        factory = method['kind'] == 'factory'
        checks.append('initialized' if factory else '!initialized')
        if factory:
            effects.append('initialized = true;')
    # Collapse adjacent fixed-width fields into a single boundary check.
    def fixed(size):
        if checks and isinstance(checks[-1], int):
            checks[-1] += size
        else:
            checks.append(size)

    for arg, _ in args:
        native = arg['type'].removeprefix('const ').removesuffix(' &')
        surface = MANAGED.get(native, native)
        if surface in DESCRIPTORS or surface == 'string':
            checks.append('!r.block(part)')
        elif native in SCALARS or native in ENUMS:
            fixed(4)
        elif surface == 'ShaderStruct':
            fixed(8)
        elif surface in HANDLES:
            fixed(12)
            checks.append('!r.block(part)')
        elif surface == 'DrawCall' and owner == 'DrawCallBatch' and method['name'] == 'DrawCall':
            checks.extend(['!r.block(part)', '!scanDraw(part)'])
            effects.append('++draws;')
        else:
            raise ValueError(f'unsupported draw scan parameter {arg}')
    checks = [f'!r.skip({c}u)' if isinstance(c, int) else c for c in checks]
    actions = ([f'if ({" || ".join(checks)}) return false;'] if checks else []) + effects
    body = '\n'.join('                ' + line for line in actions)
    return f'''            {"if" if first else "else if"} (opcode == {opcode}u)
            {{
{body}
            }}'''


def emit_method(owner, method, args, opcode, enums):
    factory = method['kind'] == 'factory'
    name = method['name']
    parameters, writers, readers, expressions = [], [], [], []
    for i, (arg, default) in enumerate(args):
        decl, write, read, expr = parameter(arg, i, enums)
        parameters.append(decl + default)
        writers.append('                ' + write)
        readers.append('                ' + read)
        expressions.append(expr)
    if name == 'SetParam':
        if len(args) != 2 or not parameters[0].startswith('string ') or not parameters[1].startswith('ShaderStruct '):
            raise ValueError(f'unsupported recording parameter binding {method["signature"]}')
        writers = [f'                w.Parameter(@{args[0][0]["name"]}, @{args[1][0]["name"]});']
    # Protect native preconditions before calling operators that index or assert.
    if name == 'SetAttachmentConfig':
        readers.append('                if (a0 >= result.GetAttachments().size()) return 4u;')
    if owner == 'ComputeBatch' and name == 'Dispatch':
        if len(args) == 1:
            check = '!a0.m_ShaderInfo.isValid() || !a0.x || !a0.y || !a0.z'
        else:
            check = '!a0.isValid() || a1.empty() || !a2 || !a3 || !a4'
            # The direct overload, including its no-dictionary variant, has
            # no Child call to advance the diagnostic location.
            writers.append('                w.FinishDispatch();')
        readers.append(f'                if ({check}) return 4u;')
    static = 'static ' if factory else ''
    target = 'new ' + owner + '()' if factory else 'this'
    cs = f'''        public {static}{owner} {name}({", ".join(parameters)})
        {{
            var record = {target};
            ref var w = ref record.Buffer;
            var mark = w.Mark();
            try
            {{
                w.Put({opcode}u);
{chr(10).join(writers)}
                return record;
            }}
            catch {{ w.Restore(mark); throw; }}
        }}'''
    call = f'{name}({", ".join(expressions)})'
    invoke = f'result = {owner}::{call};' if factory else f'if (std::addressof(result.{call}) != &result) return 4u;'
    # A decoded child is a fresh local, consumed exactly once after validation.
    if (owner, name, tuple(a['canonical'] for a, _ in args)) in OWNED_CHILDREN:
        invoke = 'graphics_backend::detail::GraphRecordTransfer::Append(result, std::move(a0));'
    if owner == 'DrawCallBatch' and factory:
        invoke += '''
                if constexpr (Policy == DrawReservePolicy::Scan)
                {
                    uint64_t count;
                    if (!scanBatchTail(r, count)) return 4u;
                    reserveDraws(result, count);
                }'''
    elif owner == 'DrawCallBatch' and name == 'DrawCall':
        readers.insert(0, '                [[maybe_unused]] const auto before = r.size;')
        readers.append('''                if constexpr (Policy == DrawReservePolicy::Estimate)
                {
                    // Use the first decoded child including opcode and block length.
                    if (result.m_DrawCalls.empty())
                        reserveDraws(result, 1u + r.size / (sizeof(opcode) + before - r.size));
                }''')
    cpp = f'''            case {opcode}u:
            {{
                if ({"initialized" if factory else "!initialized"}) return 4u;
{chr(10).join(readers)}
                {invoke}
                initialized = true;
                break;
            }}'''
    return cs, cpp


def generate(directory: Path):
    enums = {}
    for name in ENUMS:
        source = (directory / (name + '.Bindings.cs')).read_text('utf8')
        enums[name] = re.findall(r'\w+\s*=\s*(\d+),', source)
        if not enums[name]:
            raise ValueError('no values for ' + name)
    classes, functions, roots, extensions, codes = [], [], [], [], {}
    scans = {'DrawCall': [], 'DrawCallBatch': []}
    for owner in RECORDS:
        path = directory / (qualified(owner).replace('::', '__') + '.record.json')
        model = json.loads(path.read_text('utf8'))
        members, cases = [], []
        if model['type'] != qualified(owner) or not any(m['kind'] == 'factory' for m in model['methods']):
            raise ValueError(f'missing recording factory for {owner}')
        for method in model['methods']:
            if method['kind'] == 'query':
                continue
            if method['kind'] not in ('factory', 'self'):
                raise ValueError(f'{method["location"]} unverified recording method {method["signature"]}')
            for args in variants(method['args']):
                key = method['signature'] + '/' + str(len(args))
                opcode = tag(key)
                if opcode in codes:
                    raise ValueError(f'collision: {codes[opcode]} and {key}')
                codes[opcode] = key
                cs, cpp = emit_method(owner, method, args, opcode, enums)
                members.append(cs)
                cases.append(cpp)
                if owner in scans and not (owner == 'DrawCallBatch' and method['kind'] == 'factory'):
                    scans[owner].append(scan_case(owner, method, args, opcode, not scans[owner]))
        if owner in ROOTS:
            root = tag(qualified(owner))
            compute = str(owner == "ComputeBatch").lower()
            members.append(f'        internal byte[] Encode() => Buffer.Encode({root}u, {compute});')
            extensions.append(f'''        public static GPUGraph {ROOTS[owner]}(this GPUGraph graph, {owner} record)
        {{
            ArgumentNullException.ThrowIfNull(record);
            using var replay = record.Buffer.EnterReplay();
            record.Buffer.ValidateDestination(graph);
            try {{ SubmitRaw(graph, {compute}, record.Encode()); }}
            finally {{ GC.KeepAlive(record); }}
            return graph;
        }}''')
            roots.append(f'''    inline uint32_t DecodeGraphRecord({qualified(owner)}& result, const uint8_t* data,
                                      uint64_t size, BindingHandleResolver resolver)
    {{
        replay::Reader reader{{data, size, resolver}};
        uint32_t magic, type;
        if (!data || !reader.read(magic)) return 4u;
        if (magic != 0x32525047u)
            return CodeGenBindingCodec<{qualified(owner)}>::Deserialize(result, data, size, resolver);
        if (!reader.read(type) || type != {root}u) return 2u;
        replay::Reader body{{}};
        if (!reader.block(body) || reader.size) return 4u;
        return replay::decode(body, result);
    }}''')
        classes.append(f'''    public sealed class {owner}
    {{
        internal RecordBuffer Buffer = new();
        private {owner}() {{ }}
{chr(10).join(members)}
    }}''')
        functions.append(f'''    template<DrawReservePolicy Policy>
    inline uint32_t decode(Reader& r, {owner}& result)
    {{
        bool initialized = false;
        while (r.size)
        {{
            uint32_t opcode;
            if (!r.read(opcode)) return 4u;
            switch (opcode)
            {{
{chr(10).join(cases)}
            default: return 4u;
            }}
        }}
        return initialized ? 0u : 4u;
    }}''')
    declarations = '\n'.join(f'    template<DrawReservePolicy Policy = DrawReservePolicy::Scan>\n'
                             f'    inline uint32_t decode(Reader&, {name}&);' for name in RECORDS)
    functions.insert(0, declarations + '''
    template<DrawReservePolicy Policy, class T> uint32_t child(Reader& parent, T& result)
    {
        Reader r{};
        return parent.block(r) ? decode<Policy>(r, result) : 4u;
    }''')
    includes = [f'#include "{qualified(t).replace("::", "__")}.BindingCodec.h"' for t in DESCRIPTORS]
    resources = {h: channel_model(directory, h) for h in HANDLES}
    readers = [resource_reader(k, v) for k, v in resources.items()]
    writers = [resource_writer(k, v) for k, v in resources.items()]
    for template, product, replacements in [
        ('GraphRecord.cs.in', 'GraphRecord.Bindings.cs', {'RECORDS': classes, 'EXTENSIONS': extensions,
                                                         'HANDLE_WRITERS': writers}),
        ('GraphReplay.h.in', 'GraphReplay.BindingCodec.h',
         {'INCLUDES': includes, 'HANDLE_READERS': readers, 'METHODS': functions, 'ROOTS': roots,
          'DRAW_SCAN': scans['DrawCall'], 'BATCH_SCAN': scans['DrawCallBatch']})]:
        text = (HERE / template).read_text('utf8')
        for token, blocks in replacements.items():
            text = text.replace('@' + token + '@', '\n'.join(blocks))
        (directory / product).write_bytes(text.encode('utf8'))
    print(f'  [recording] {len(RECORDS)} types, {len(codes)} overloads including native defaults')
