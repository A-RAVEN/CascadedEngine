from pathlib import Path
import shutil, subprocess, sys
p=Path(sys.argv[1]).resolve()
b=Path('out/build/x64-relWithDebugInfo').resolve()
shadow=p/b.name/'bin'
shutil.copytree(b/'bin',shadow,ignore=shutil.ignore_patterns('*.ilk','*.pdb','*.lib','*.exp','*.tracy','test_output','cache','cef.log'))
m=p/'managed'
shutil.copytree('Scripting/Managed',m,ignore=shutil.ignore_patterns('bin','obj'))
f=m/'Editor/CefPanelHost.cs'
s=f.read_text('utf8')
def inject(key,content):
    global s
    assert s.count(key)==1
    s=s.replace(key,content)
key='private static void ApplyViewSize(SceneViewRect rect)'
inject(key,'''private static long auditStart, auditHideUntil;
        private static int auditN, auditLast, auditFrame;
        '''+key)
key='int height = (int)Math.Round(rect.height);'
inject(key, key+'''
            if (auditStart==0) auditStart=Environment.TickCount64;
            if (Environment.TickCount64-auditStart>2500 && auditN<9) {
                width=356 + ((auditN+1)%9)*8;
                height=240;
                if (width!=s_viewWidth) auditFrame=s_panel.FrameCount();
                else if (s_panel.FrameCount()>auditFrame && s_panel.TextureWidth()==width && s_panel.TextureHeight()==height) {
                    using (Profiler.Scope("Test.CefResizeDelivered")) {
                        System.Console.Error.WriteLine($"[RESIZE] {width}x{height} frame={s_panel.FrameCount()}");
                    }
                    if (++auditN==9) auditHideUntil=Environment.TickCount64+350;
                }
            }
''')
key='s_waitingFirstFrame = 0;'
inject(key,'''if (auditHideUntil>Environment.TickCount64)
            {
                DrawErrorState("Visibility test");
                return false;
            }
            '''+key)
f.write_text(s,'utf8')
with (p/'managed.log').open('wb') as out:
    subprocess.run(['dotnet','build',m/'Scripting.Managed.csproj','-c','Release','-p:NuGetAudit=false',
                    f'-p:CascadedBindingDir={b}/codegen/bindings','-o',p/'mout'],stdout=out,stderr=subprocess.STDOUT,check=True)
shutil.copyfile(p/'mout/Scripting.Managed.dll',shadow/'Scripting.Managed.dll')
