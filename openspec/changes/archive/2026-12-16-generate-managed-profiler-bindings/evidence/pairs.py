from pathlib import Path
from types import SimpleNamespace
from tempfile import mkdtemp
import gzip, sys, json, statistics
sys.path.insert(0,'Tools')
import check_managed_profiler as probe

def evaluate(data):
    assert len(data)==6
    costs={'off':[], 'tracy':[]}
    for i,pair in enumerate(data):
        assert [row['mode'] for row in pair]==(['off','tracy'] if i%2==0 else ['tracy','off'])
        for row in pair:
            assert row['sha256']==data[0][0]['sha256']
            result=probe.check_case(row)['benchmark']
            costs[row['mode']].append(round((result['hot']['elapsedNs']-result['baseline']['elapsedNs'])/result['iterations'],2))
    for mode,values in costs.items():
        print(mode, values, statistics.median(values))
    print('median paired delta',statistics.median(b-a for a,b in zip(costs['off'],costs['tracy'])))

target=Path(__file__).with_name("pairs.json.gz")
if '--collect' in sys.argv:
    args=SimpleNamespace(build=Path("out/build/x64-relWithDebugInfo").resolve(),tools=Path("tmp/tracy/bin").resolve())
    folder=Path(mkdtemp(dir=Path('tmp/managed-profiler').resolve(),prefix='pairs-'))
    print(folder,flush=True)
    data=[]
    for i in range(6):
        pair=[]
        for mode in (['off','tracy'] if i%2==0 else ['tracy','off']):
            row=probe.collect_case(mode,args,folder/f'{i}-{mode}')
            row['sha256']=probe.fingerprints(args.build)
            probe.check_case(row)
            pair.append(row)
        data.append(pair)
        print('pair',i+1,flush=True)
    evaluate(data)
    (folder / "pairs.json.gz").write_bytes(gzip.compress(json.dumps(data,separators=(',',':')).encode(),mtime=0))
else:
    evaluate(json.loads(gzip.decompress(target.read_bytes())))
