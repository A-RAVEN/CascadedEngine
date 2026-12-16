import json,sys,tempfile
from pathlib import Path
sys.path.insert(0,'Tools/CodeGen')
from check_bindings import check_copy_overloads, type_blocks
p=Path('out/build/x64-relWithDebugInfo/codegen/bindings')
stem='graphics_backend__GPUGraph'
model=stem+'.binding-model.json'
cs=(p/(stem+'.Bindings.cs')).read_text('utf8')
def errors(code,root=p):
 surface=next(b['body'] for b in type_blocks(code) if b['name']=='GPUGraph')
 fail=[]
 check_copy_overloads(root,stem,code,surface,['ScheduleData','ScheduleData_2'],['ScheduleData']*4,fail)
 return fail
assert not errors(cs)
for old,new in (
 ('offset, 1);','offset, 0);'),
 ('offset, 1);','0, 1);'),
 ('dataPtr, (ulong)data.Length, offset, 1);','dataPtr, 0, offset, 1);'),
 ('(data.IsEmpty)','(false)'),
 ('public GPUGraph ScheduleData(ImageHandle imageHandle, global::System.ReadOnlySpan<byte>', 'public GPUGraph ScheduleData(BufferHandle imageHandle, global::System.ReadOnlySpan<byte>'),
 ('BufferHandle bufferHandle, global::System.ReadOnlySpan<byte>', 'BufferHandle bufferHandle, byte[]'),
 ('GPUGraphBindings.ScheduleData_2(lease.Self, bufferHandle.Kind, bufferHandle.Handle, bufferHandleNamePtr, (ulong)bufferHandleNameBytes.Length, dataPtr, (ulong)data.Length, offset, 1);','GPUGraphBindings.Other(lease.Self);')):
 assert old in cs and errors(cs.replace(old,new)), old
with tempfile.TemporaryDirectory() as d:
 (Path(d)/model).write_text((p/model).read_text('utf8').replace('"copy"', '"call"'),encoding='utf8')
 assert errors(cs,Path(d))
print("PASS valid projection and 8 corrupted projections rejected")
