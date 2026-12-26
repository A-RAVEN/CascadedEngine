"""Cross-check actual native switch cases and managed command IDs, then exercise policy failures."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import tempfile
import shutil

import graph_records
from check_bindings import checked_raster_transfer, extract_thunks


def check_transfers(directory):
    interface = 'graphics_backend::GPUGraph'
    thunks = extract_thunks((directory/'graphics_backend__GPUGraph.Bindings.cpp').read_text('utf8'))
    for member in ('Rast', 'AddPass'):
        body = thunks[member][1]
        if not checked_raster_transfer(interface, member, body):
            raise ValueError(f'missing checked {member} transfer')
        for fragment in ('DecodeGraphRecord', 'if (blockCode != 0u)', 'return;',
                         'GraphRecordTransfer::Append', 'std::move', '!= object'):
            damaged = body.replace(fragment, '', 1)
            if checked_raster_transfer(interface, member, damaged):
                raise ValueError(f'accepted {member} without {fragment}')
    for file, count in [('graphics_backend__RenderPass.BindingCodec.h', 2), ('GraphReplay.BindingCodec.h', 3)]:
        if (directory/file).read_text('utf8').count('graphics_backend::detail::GraphRecordTransfer::Append(') != count:
            raise ValueError(f'unexpected transfer count in {file}')
    print('Checked checked raster transfers and negative controls')


def check(out):
    csharp = (out/'GraphRecord.Bindings.cs').read_text('utf8')
    native = (out/'GraphReplay.BindingCodec.h').read_text('utf8')
    ids = Counter(re.findall(r'w\.Put\((\d+)u\);', csharp))
    cases = Counter(re.findall(r'case (\d+)u:', native))
    if not ids or ids != cases or max(ids.values()) != 1:
        raise ValueError(f'writer/replay mismatch {ids-cases} {cases-ids}')
    for required in ['DrawCall Draw(', 'DrawCall DrawIndexed(', 'RenderPass New(',
                     'DrawCallBatch VertexStream(', 'DrawCallBatch DrawCall(', 'RenderPass Batch(',
                     'GPUGraph Rast(', 'GPUGraph Comp(', 'ComputeBatch Dispatch(']:
        if required not in csharp:
            raise ValueError('missing ' + required)
    print(f'{len(ids)} distinct commands with matching writers and replay cases')


def exercise(directory):
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for pattern in ('*.record.json', '*.channels.json', 'E*.Bindings.cs', 'GraphRecord.Bindings.cs', 'GraphReplay.BindingCodec.h'):
            for path in directory.glob(pattern):
                shutil.copyfile(path, d/path.name)
        native = d/'GraphReplay.BindingCodec.h'
        cs = d/'GraphRecord.Bindings.cs'
        native.write_text(native.read_text('utf8').replace('case ', 'omitted ', 1), encoding='utf8')
        try:
            check(d)
        except ValueError as err:
            print('Expected rejection:', err)
        else:
            raise AssertionError('missing opcode accepted')
        graph_records.generate(d)
        for path in (native, cs):
            if path.read_bytes() != (directory/path.name).read_bytes():
                raise AssertionError(path)
        mapping = d/'graphics_backend__ImageHandle.channels.json'
        original = mapping.read_bytes()
        for bad in ('missing', 'duplicate', 'owner'):
            model = json.loads(original)
            if bad == 'missing':
                mapping.unlink()
            else:
                if bad == 'duplicate':
                    model['channels'].append(model['channels'][0])
                else:
                    model['type'] = 'other::ImageHandle'
                mapping.write_text(json.dumps(model), encoding='utf8')
            try:
                graph_records.generate(d)
            except (FileNotFoundError, ValueError) as err:
                if mapping.name not in str(err):
                    raise
                print('Expected channel rejection:', err)
            else:
                raise AssertionError(f'accepted {bad} resource metadata')
            mapping.write_bytes(original)
        path = d/'graphics_backend__DrawCall.record.json'
        record = json.loads(path.read_text('utf8'))
        draw = next(m for m in record['methods'] if m['name'] == 'Draw')
        if draw['args'][1]['default'] != '1':
            raise AssertionError('original draw default changed')
        draw['args'][1]['default'] = '7'
        path.write_text(json.dumps(record), encoding='utf8')
        graph_records.generate(d)
        if 'uint @instanceCount = 7' not in cs.read_text('utf8'):
            raise AssertionError('managed default did not update')
        if native.read_bytes() != (directory/native.name).read_bytes():
            raise AssertionError('managed default changed native replay')
        draw['kind'] = 'unverified'
        path.write_text(json.dumps(record), encoding='utf8')
        try:
            graph_records.generate(d)
        except ValueError as err:
            if 'DrawCall::Draw(' not in str(err):
                raise AssertionError('missing Draw diagnostic')
            print('Expected rejection:', err)
        else:
            raise AssertionError('unverified self accepted')
        print('Checked deterministic output, declaration defaults, self contract')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--product-dir', type=Path,
                        default=Path(__file__).resolve().parents[2]/'out/build/x64-debug/codegen/bindings')
    args = parser.parse_args()
    check(args.product_dir)
    check_transfers(args.product_dir)
    exercise(args.product_dir)
