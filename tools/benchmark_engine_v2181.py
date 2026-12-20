"""Matched v2.18.0/v2.18.1 native fixtures; isolated profiles, no installation.
Run after building; do not compile or run another benchmark concurrently.
"""
import argparse, ctypes, hashlib, json, os, subprocess, time
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser();p.add_argument('--phase',choices=['streaming','scenes','proxies','automation','traversal'],required=True)
p.add_argument('--output',type=Path,required=True);p.add_argument('--repeats',type=int,default=2);p.add_argument('--distances',type=int,nargs='+');p.add_argument('--recovery-seconds',type=int,default=15)
p.add_argument('--baseline',type=Path,default=ROOT/'build/v2181-validation/baseline-instrumented/Release/VoxelFrontier.exe')
p.add_argument('--candidate',type=Path,default=ROOT/'build/installed-release/Release/VoxelFrontier.exe')
p.add_argument('--generator',type=int,default=23)
p.add_argument('--flight-seconds',type=int,default=8)
p.add_argument('--affinity',type=int,help='Logical CPUs to assign before streaming workers start')
a=p.parse_args()
if a.affinity is not None and (a.phase!='streaming' or a.affinity<1):
 p.error('--affinity requires streaming and a positive processor count')
out=a.output.resolve();out.mkdir(parents=True,exist_ok=False)
old=a.baseline.resolve()
new=a.candidate.resolve()
drivers={'old':ROOT/'build/v2181-validation/baseline-driver/Release/StabilityDriver.exe','new':ROOT/'build/v2181-validation/driver/Release/StabilityDriver.exe'}
executables=drivers.values() if a.phase in ('automation','traversal') else (old,new)
(out/'method.json').write_text(json.dumps({'phase':a.phase,'seed':20260917,'generator':a.generator,'repeats':a.repeats,'distances':a.distances,'flight_seconds':a.flight_seconds,'recovery_seconds':a.recovery_seconds,'affinity':a.affinity,'binaries':{str(x):hashlib.sha256(x.read_bytes()).hexdigest() for x in executables},'note':'No concurrent workloads. Affinity is a logical-CPU proxy, not physical low-end certification.'},indent=2), encoding='utf-8')
def run(name,exe,args,cpus=None,extra=None):
 dest=out/name;dest.mkdir();profile=out/(name+'-profile');profile.mkdir()
 (profile/'voxel_settings.cfg').write_text('terrain_lod=1\nocclusion_culling=1\nmusic_volume=0\nterrain_memory_budget=1\n' if cpus else 'terrain_lod=1\nocclusion_culling=1\nmusic_volume=0\n', encoding='utf-8')
 (profile/'.voxel_test_sandbox').touch()
 temporary=dest/'tmp';temporary.mkdir()
 env=dict(os.environ,VOXEL_FRONTIER_DATA_DIR=str(profile),TEMP=str(temporary),TMP=str(temporary));env.update(extra or {})
 args=[str(s).replace('{out}',str(dest)) for s in args]
 start=time.time();print('Starting',name,flush=True)
 with (dest/'run.log').open('w') as f:
  flags=subprocess.CREATE_NO_WINDOW
  if cpus:flags|=0x00000004 # CREATE_SUSPENDED is not exported by all Python builds
  child=subprocess.Popen([str(exe),*args],cwd=profile,env=env,stdout=f,stderr=subprocess.STDOUT,creationflags=flags)
  if cpus:
   try:
    # The child cannot initialize its worker pools before affinity is applied.
    kernel=ctypes.WinDLL('kernel32',use_last_error=True);native=ctypes.WinDLL('ntdll')
    kernel.GetProcessAffinityMask.argtypes=[ctypes.c_void_p,ctypes.POINTER(ctypes.c_size_t),ctypes.POINTER(ctypes.c_size_t)]
    kernel.SetProcessAffinityMask.argtypes=[ctypes.c_void_p,ctypes.c_size_t]
    native.NtResumeProcess.argtypes=[ctypes.c_void_p];native.NtResumeProcess.restype=ctypes.c_long
    available=ctypes.c_size_t();system=ctypes.c_size_t();handle=ctypes.c_void_p(int(child._handle))
    if not kernel.GetProcessAffinityMask(handle,ctypes.byref(available),ctypes.byref(system)):raise ctypes.WinError(ctypes.get_last_error())
    bits=[i for i in range(64) if available.value&(1<<i)]
    if len(bits)<cpus:raise RuntimeError(f'Requested {cpus} logical CPUs, available {len(bits)}')
    mask=sum(1<<i for i in bits[:cpus])
    if not kernel.SetProcessAffinityMask(handle,mask):raise ctypes.WinError(ctypes.get_last_error())
    if native.NtResumeProcess(handle)<0:raise RuntimeError('Unable to resume benchmark child')
   except BaseException:
    child.kill();child.wait();raise
  result=child.wait()
 with (out/'events.jsonl').open('a') as f:f.write(json.dumps({'name':name,'seconds':time.time()-start,'exit':result,'logical_cpus':cpus})+'\n')
 if result:raise RuntimeError((name,result))
 print('Completed',name,round(time.time()-start,2),flush=True)
def order(repeat):return [('old',old),('new',new)] if repeat%2==0 else [('new',new),('old',old)]
base=[f'--generator={a.generator}','--seed=20260917']
if a.phase=='streaming':
 for rd in (a.distances or (8,16,32,64)):
  for repeat in range(a.repeats if rd<64 else 1):
   for variant,exe in order(repeat):run(f'{variant}-rd{rd}-{repeat}',exe,base+['--streaming-benchmark={out}',f'--streaming-rd={rd}',f'--streaming-flight-seconds={a.flight_seconds}',f'--streaming-recovery-seconds={a.recovery_seconds}'],cpus=a.affinity)
elif a.phase=='scenes':
 for rd in (a.distances or (8,16,32)):
  for repeat in range(a.repeats):
   for variant,exe in order(repeat):run(f'{variant}-rd{rd}-{repeat}',exe,base+['--optimization-benchmark={out}',f'--optimization-rd={rd}','--optimization-scene=all','--optimization-lod=1','--optimization-occlusion=1'])
elif a.phase=='proxies':
 for cpus in (2,4):
  for repeat in range(a.repeats):
   for variant,exe in order(repeat):run(f'{variant}-cpu{cpus}-{repeat}',exe,base+['--streaming-benchmark={out}','--streaming-rd=16','--streaming-flight-seconds=8',f'--streaming-recovery-seconds={a.recovery_seconds}'],cpus=cpus)
elif a.phase=='automation':
 for repeat in range(a.repeats):
  for variant,_ in order(repeat):
   for fixture in ('benchmark','sparse'):run(f'{variant}-{fixture}-{repeat}',drivers[variant],[f'--automation-{fixture}','{out}'])
elif a.phase=='traversal':
 for rd in (a.distances or (8,16,32)):
  for count in (100,1000,10000):
   for variant,_ in order(0):run(f'{variant}-rd{rd}-n{count}',drivers[variant],['--traversal',rd,'{out}'],extra={'VOXEL_AUTOMATION_FIXTURE':str(count)})
print('Matched phase complete:',out,flush=True)
