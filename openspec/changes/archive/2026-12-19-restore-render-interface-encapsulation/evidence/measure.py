from pathlib import Path
import hashlib,json,collections,sys,subprocess as sp,re,bisect
p=Path(sys.argv[1]).resolve()
result={}
for api in ['vulkan','d3d12']:
    d=p/api
    if not d.exists():
        for op,cmd in [('capture',['capture','--editor','--backend',api,'--duration','13','--build',p/'x64-relWithDebugInfo','--output',d]), ('spikes',['spikes',d/'capture.tracy'])]:
            with (p/f'{api}.{op}.json').open('wb') as out:
                sp.run([sys.executable,'-B','Tools/profile.py',*cmd,'--json'],stdout=out,check=True)
    meta=json.loads((d/'manifest.json').read_bytes())
    spikes=json.loads((p/f'{api}.spikes.json').read_bytes())
    assert meta['healthy'] and meta['readable'] and meta['hostExit']==meta['captureExit']==0 and meta['sha256']==hashlib.sha256((d/'capture.tracy').read_bytes()).hexdigest()==spikes['sha256'] and spikes['frameErrors']==0
    zones=collections.defaultdict(list)
    with sp.Popen(['tmp/tracy/bin/tracy-csvexport.exe','-u','-s','|',d/'capture.tracy'],stdout=sp.PIPE) as proc:
        next(proc.stdout)
        for row in proc.stdout:
            if not row.startswith((b'Test.CefResizeDelivered|',b'Editor.CefPump|',b'Editor.RunFrame|',b'present|')):continue
            label,_,_,t,dt,tid,_=row.split(b'|')
            zones[label.decode()].append([int(t),int(t)+int(dt),int(tid)])
        assert proc.wait()==0
    for items in zones.values():items.sort()
    print(api,{k:len(v) for k,v in zones.items()},flush=True)
    runs=zones['Editor.RunFrame']
    present=zones['present']
    assert len(runs)==len(present)==meta['frames']
    log=(d/'host.log').read_text('utf8',errors='replace')
    widths=[(int(w),int(n)) for w,n in re.findall(r'\[RESIZE\] (\d+)x240 frame=(\d+)',log)]
    devices=log.count('External texture descriptor device create')
    visible=re.findall(r'CEF view visible=(\d)',log)
    print(widths,devices,visible,flush=True)
    assert [w for w,n in widths]==list(range(364,421,8))+[356] and all(a[1]<b[1] for a,b in zip(widths,widths[1:]))
    assert devices==(1 if api=='vulkan' else 0) and '01' in ''.join(visible) and 'DevTools listening on' not in log
    assert len(zones['Test.CefResizeDelivered'])==9
    timings=[]
    for (w,n),(t,end,tid) in zip(widths,zones['Test.CefResizeDelivered']):
        j=bisect.bisect_right([x[0] for x in runs],t)-1
        assert j>0 and end<=runs[j][1] and runs[j][0]<=present[j][0]<=runs[j][1]
        pump,=[(b-a) for a,b,_ in zones['Editor.CefPump'] if runs[j][0]<=a<=b<=t]
        timings.append(dict(width=w,copy=n,run=j+1,pumpMs=round(pump/1e6,4),presentMs=round((present[j][0]-present[j-1][0])/1e6,4)))
    print(api,timings,flush=True)
    result[api]=dict(sha256=meta['sha256'],modules=meta['modules'],frames=meta['frames'],devices=devices,visible=visible,timings=timings)
    (p/'result.json').write_text(json.dumps(result,indent=2)+'\n','utf8')
