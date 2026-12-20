"""Run v2.20.2 visual polish and preserved regressions in isolated profiles."""
import argparse,csv,json,os,subprocess,hashlib
from pathlib import Path
R=Path(__file__).resolve().parents[1];p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True);p.add_argument('--phase',choices=['functional','release','generation','effects','particles','underwater'],required=True)
p.add_argument('--driver',type=Path,default=R/'build/v2202-validation/driver/Release/StabilityDriver.exe')
p.add_argument('--demo-driver',type=Path,default=R/'build/v2202-validation/demo-driver/Release/StabilityDriver.exe')
p.add_argument('--full',type=Path,default=R/'build/installed-release/Release/VoxelFrontier.exe')
p.add_argument('--demo',type=Path,default=R/'dist/VoxelFrontier-v2.20.2-Windows-Standalone.exe')
a=p.parse_args();out=a.output.resolve();out.mkdir(parents=True,exist_ok=False)
driver=a.driver.resolve();demo_driver=a.demo_driver.resolve();full=a.full.resolve();demo=a.demo.resolve();results=[]
def run(name,exe,args):
 dest=out/name;dest.mkdir();profile=out/(name+'-profile');profile.mkdir();(profile/'voxel_settings.cfg').write_text('render_distance=2\nmaster_volume=0\nmusic_volume=0\n', encoding='utf-8');(profile/'.voxel_test_sandbox').touch()
 temporary=dest/'tmp';temporary.mkdir();env=dict(os.environ,VOXEL_FRONTIER_DATA_DIR=str(profile),TEMP=str(temporary),TMP=str(temporary))
 args=[str(v).replace('{out}',str(dest)) for v in args];print('Running',name,flush=True)
 with (dest/'run.log').open('w') as f:code=subprocess.run([str(exe),*args],cwd=profile,env=env,stdout=f,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW).returncode
 results.append({'name':name,'exit':code,'exe_sha256':hashlib.sha256(exe.read_bytes()).hexdigest()});(out/'results.json').write_text(json.dumps(results,indent=2), encoding='utf-8')
 if code:raise RuntimeError((name,code))
 if name.startswith('demo-'):
  forbidden=[x for x in profile.rglob('*') if x.is_file() and (x.suffix in ['.vxi','.vxw','.vps','.vxm','.vtn'] or x.name in ['save.checkpoint','checkpoint.manifest','.session.lock','world.info','world_seed.txt'])];assert not forbidden,forbidden
 print('Passed',name,flush=True)
if a.phase=='underwater':
 for label,exe in [('before',R/'build/v2202-validation/baseline-driver/Release/StabilityDriver.exe'),('after',driver)]:run('underwater-'+label,exe,['--village-underwater','{out}'])
 assert (out/'underwater-before/camera.csv').read_bytes()==(out/'underwater-after/camera.csv').read_bytes()
elif a.phase=='particles':
 import struct
 for label,exe in [('before',R/'build/v2202-validation/baseline-driver/Release/StabilityDriver.exe'),('after',driver),('demo',demo_driver)]:run(('demo-' if label=='demo' else '')+'particles-'+label,exe,['--village-particle-stress','{out}'])
 comparisons={}
 for bursts in [0,32,128]:
  pixels=[]
  for label in ['before','after']:
   data=next((out/('particles-'+label)/('particles-'+str(bursts))).glob('*.bmp')).read_bytes();offset=struct.unpack_from('<I',data,10)[0];pixels.append(data[offset:])
  assert pixels[0]==pixels[1],('combat pixels changed',bursts)
  comparisons[str(bursts)]={'byte_identical_pixels':True,'sha256':hashlib.sha256(pixels[0]).hexdigest()}
 (out/'pixel-comparison.json').write_text(json.dumps(comparisons,indent=2),encoding='utf-8')
elif a.phase=='effects':
 for variant,exe in [('full',driver),('demo',demo_driver)]:run(variant+'-atmosphere',exe,['--village-atmosphere','{out}'])
 run('route-before',R/'build/v2202-validation/baseline-driver/Release/StabilityDriver.exe',['--village-route','{out}',30,8])
 run('route-after',driver,['--village-route','{out}',30,8])
elif a.phase=='functional':
 for suite in ['village-tests','adventure-tests','adventure-review','subsystems','game','checkpoint','engine-integrity','engine-graphics','engine-tests','engine-stream-stress','automation','automation-stabilization','building','creative-ui','qol','farming']:
  run(suite,driver,[] if suite=='subsystems' else ['--'+suite,'{out}'])
 run('legacy-building',driver,['--building-foundation',R/'tests/fixtures/building-v2151'])
elif a.phase=='generation':
 run('full-adventure-generation',driver,['--adventure-generation','{out}'])
 run('demo-adventure-tests',demo_driver,['--adventure-tests','{out}'])
 run('demo-adventure-generation',demo_driver,['--adventure-generation','{out}'])
 for suite in ['validate','spawns','ecosystems','freeze']:run('full-'+suite,driver,['--generation-'+suite,'{out}'])
 for suite in ['validate','freeze']:run('demo-'+suite,demo_driver,['--generation-'+suite,'{out}'])
 for variant in ['full','demo']:
  import zipfile
  with zipfile.ZipFile(R/'tests/fixtures/v23-exact-v2180.zip') as z:
   m=json.loads(z.read('manifest.json'))
   assert all((out/(variant+'-freeze')/n).read_bytes()==z.read(n) for n in m['files'])
 for variant,exe in [('full',driver),('demo',demo_driver)]:
  run(variant+'-freeze24',exe,['--generation-freeze24','{out}'])
  with zipfile.ZipFile(R/'tests/fixtures/v24-exact-v2190.zip') as z:
   files=json.loads(z.read('manifest.json'))['files'];assert len(files)==738
   for name,sha in files.items():
    data=z.read(name);assert hashlib.sha256(data).hexdigest()==sha and (out/(variant+'-freeze24')/name).read_bytes()==data,(variant,name)
elif a.phase=='release':
 for variant,exe in [('full',full),('demo',demo)]:
  suites=['transport','command','survival','weather','fluid','reset','spectator','menu','optimization','patch272','ui'] if variant=='full' else ['transport','command','survival','weather','fluid','menu','optimization','patch272','ui']
  for suite in suites:run(variant+'-'+suite,exe,['--optimization-smoke={out}' if suite=='optimization' else '--'+suite+'-smoke','--seed=991'])
  def hashes(path):return {(x['seed'],x['version'],x['x'],x['z']):(x['hash'],x['bytes']) for x in csv.DictReader(path.open())}
  expected=hashes(R/f'docs/generator-v23/historical-{variant}.csv');actual=hashes(out/(variant+'-optimization')/'chunk-hashes.csv');assert actual==expected and len(actual)==663,(variant,len(actual))
print('All selected regressions passed',flush=True)
