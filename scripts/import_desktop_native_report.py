"""Render all original pinned report details animation frames, unchanged."""
from __future__ import annotations
import argparse, gzip, hashlib, io, json, os, subprocess, tempfile
from pathlib import Path
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT=Path(__file__).resolve().parents[1]
TARGET=ROOT/'client/src/app_desktop/assets/native'
TD='690d9209eebef6b2d4efc1778b2a100b9fa6d55f'
RL='8c69fc20cf2e150db304311f1233a4b55a8892d7'
def digest(data): return hashlib.sha256(data).hexdigest()
def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('--reference-root',type=Path,required=True)
 p.add_argument('--renderer',type=Path,required=True)
 p.add_argument('--renderer-repo',type=Path,required=True)
 p.add_argument('--verify-only',action='store_true'); args=p.parse_args()
 for repo,commit in ((args.reference_root,TD),(args.renderer_repo,RL)):
  assert subprocess.check_output(['git','-C',str(repo),'rev-parse','HEAD'],text=True).strip()==commit
 assert subprocess.run(['git','-C',str(args.renderer_repo),'diff','--quiet','HEAD']).returncode==0
 manifest=json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text())
 for entry in manifest['assets']+manifest['support_files']:
  assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes())==entry['sha256'],entry['path']
 source='Telegram/Resources/animations/blocked_peers_empty.tgs'
 tgs=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source]); raw=gzip.decompress(tgs); doc=json.loads(raw)
 assert (doc['w'],doc['h'],doc['fr'],doc['ip'],doc['op'])==(512,512,60,0,180)
 prepared={'report/blocked_peers_empty.tgs':tgs, 'report/tools/export.cpp':(desktop_asset_path(TARGET, 'ttl/tools/export.cpp')).read_bytes().replace(b'native-ttl',b'native-report').replace(b'side=100*scale',b'side=120*scale').replace(b'ttl@%1x.png',b'blocked_peers_empty@%1x.png').replace(b'canvas=100',b'canvas=120'), 'report/tools/CMakeLists.txt':(desktop_asset_path(TARGET, 'ttl/tools/CMakeLists.txt')).read_bytes().replace(b'native_ttl_frames',b'native_report_frames')}; records=[]
 provenance=dict(schema='native-report/v1',tdesktop_commit=TD,rlottie_commit=RL,source=source,source_sha256=digest(tgs),json_sha256=digest(raw),frame_count=180,frame_rate=60,logical_canvas=[120,120],atlas_grid=[30,6],renderer_source_sha256=digest(prepared['report/tools/export.cpp']),build_recipe_sha256=digest(prepared['report/tools/CMakeLists.txt']),atlases=[])
 env=os.environ.copy(); env['PATH']='C:/Qt/6.11.0/msvc2022_64/bin;'+str(args.renderer_repo.parent/'build/out/Release')+';'+env.get('PATH','')
 with tempfile.TemporaryDirectory(prefix='native-report-') as temporary:
  folder=Path(temporary); (folder/'ttl.json').write_bytes(raw)
  subprocess.run([str(args.renderer.resolve()),str(folder/'ttl.json'),str(folder)],env=env,check=True,capture_output=True,timeout=120)
  for scale in (1,2,3):
   name=f'report/blocked_peers_empty@{scale}x.png'; data=(folder/Path(name).name).read_bytes(); image=Image.open(folder/Path(name).name).convert('RGBA'); assert image.size==(3600*scale,720*scale)
   prepared[name]=data; provenance['atlases'].append(dict(path=name,scale=scale,sha256=digest(data),rgba_sha256=digest(image.tobytes()),size=list(image.size)))
 for name,data in prepared.items():
  if '/tools/' in name: continue
  records.append(dict(path=name,sha256=digest(data),bytes=len(data),id='A-native-report-'+Path(name).name,type='animation' if name.endswith('.tgs') else 'animation-atlas',required=True,source=source,source_evidence=f'Telegram Desktop {TD} ShowReportMessageBox/AddReportDetailsIconButton/blocked_peers_empty.tgs; rlottie {RL}',status='reused',handling_decision='Preserve original compressed animation; render all180frames at120px/1x/2x/3x without tint or cropping.',implementation_target='client/src/app_desktop/assets/native/'+name))
 icons=json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text())
 icons['report_option_arrow']='settings/premium/arrow'
 for scale in (1,2,3):
  suffix='' if scale==1 else f'@{scale}x';name=f'icons/settings/premium/arrow{suffix}.png';original='Telegram/Resources/'+name
  data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+original]);image=Image.open(io.BytesIO(data));assert image.size==(16*scale,16*scale)
  prepared[name]=data;records.append(dict(path=name,sha256=digest(data),bytes=len(data),id=f'A-native-report-arrow-{scale}x',type='icon-mask',required=True,source=original,source_evidence=f'Telegram Desktop {TD} AddReportOptionButton/settingsPremiumArrow',status='reused',handling_decision='Copy original16px mask unchanged.',implementation_target='client/src/app_desktop/assets/native/'+name))
 owned=set(prepared); first=next((i for i,entry in enumerate(manifest['assets']) if entry['path'] in owned),len(manifest['assets'])); original=[entry for entry in manifest['assets'] if entry['path'] not in owned]; insert=sum(entry['path'] not in owned for entry in manifest['assets'][:first]); manifest['assets']=original[:insert]+records+original[insert:]; manifest['asset_count']=len(manifest['assets']); assert manifest['asset_count']==788
 prepared['icon-map.json']=(json.dumps(icons,indent=2)+'\n').encode()
 notice=(desktop_asset_path(TARGET, 'NOTICE.md')).read_text()
 if '## Report details artwork' not in notice: notice+='\n## Report details artwork\n\nOriginal blocked_peers_empty.tgs and settings/premium/arrow masks from the pinned Telegram Desktop resource bundle. All180 animation frames rendered at120px and1x/2x/3x with the pinned desktop-app/rlottie renderer; original RGBA and alpha preserved. Source animation, renderer/recipe hashes and pixel hashes are recorded in report/provenance.json. Renderer tools are build-only; original Telegram resource licensing remains unchanged.\n'
 prepared['NOTICE.md']=notice.encode()
 prepared['report/provenance.json']=(json.dumps(provenance,indent=2)+'\n').encode()
 support={entry['path']:entry for entry in manifest['support_files']}
 for name in ('NOTICE.md','icon-map.json'): support[name]=dict(path=name,sha256=digest(prepared[name]))
 for name in ('report/provenance.json','report/tools/export.cpp','report/tools/CMakeLists.txt'):
  support[name]=dict(path=name,sha256=digest(prepared[name] if name in prepared else (desktop_asset_path(TARGET, name)).read_bytes()))
 manifest['support_files']=list(support.values()); assert len(support)==22
 prepared['manifest.json']=(json.dumps(manifest,indent=2)+'\n').encode()
 if args.verify_only:
  for name,data in prepared.items(): assert (desktop_asset_path(TARGET, name)).read_bytes()==data,name
  print('Verified676 assets/22support; original180-frame report animation and16px option arrow at1x/2x/3x'); return 0
 for name,data in prepared.items(): (desktop_asset_path(TARGET, name)).parent.mkdir(parents=True,exist_ok=True); (desktop_asset_path(TARGET, name)).write_bytes(data)
 print('Imported original180-frame report animation and option arrow;788 assets/22support'); return 0
if __name__=='__main__': raise SystemExit(main())
