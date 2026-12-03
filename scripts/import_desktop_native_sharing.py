"""Render all original pinned sharing details animation frames, unchanged."""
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
 source='Telegram/Resources/animations/stop.tgs'
 tgs=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source]); raw=gzip.decompress(tgs); doc=json.loads(raw)
 assert (doc['w'],doc['h'],doc['fr'],doc['ip'],doc['op'])==(512,512,60,0,90)
 prepared={'sharing/stop.tgs':tgs, 'sharing/tools/export.cpp':(desktop_asset_path(TARGET, 'report/tools/export.cpp')).read_bytes().replace(b'native-report',b'native-sharing').replace(b'180',b'90').replace(b'side*6',b'side*3').replace(b'grid=30x6',b'grid=30x3').replace(b'blocked_peers_empty',b'stop'), 'sharing/tools/CMakeLists.txt':(desktop_asset_path(TARGET, 'report/tools/CMakeLists.txt')).read_bytes().replace(b'native_report_frames',b'native_sharing_frames')}; records=[]
 provenance=dict(schema='native-sharing/v1',tdesktop_commit=TD,rlottie_commit=RL,source=source,source_sha256=digest(tgs),json_sha256=digest(raw),frame_count=90,frame_rate=60,logical_canvas=[120,120],atlas_grid=[30,3],renderer_source_sha256=digest(prepared['sharing/tools/export.cpp']),build_recipe_sha256=digest(prepared['sharing/tools/CMakeLists.txt']),atlases=[])
 env=os.environ.copy(); env['PATH']='C:/Qt/6.11.0/msvc2022_64/bin;'+str(args.renderer_repo.parent/'build/out/Release')+';'+env.get('PATH','')
 with tempfile.TemporaryDirectory(prefix='native-sharing-') as temporary:
  folder=Path(temporary); (folder/'ttl.json').write_bytes(raw)
  subprocess.run([str(args.renderer.resolve()),str(folder/'ttl.json'),str(folder)],env=env,check=True,capture_output=True,timeout=120)
  for scale in (1,2,3):
   name=f'sharing/stop@{scale}x.png'; data=(folder/Path(name).name).read_bytes(); image=Image.open(folder/Path(name).name).convert('RGBA'); assert image.size==(3600*scale,360*scale)
   prepared[name]=data; provenance['atlases'].append(dict(path=name,scale=scale,sha256=digest(data),rgba_sha256=digest(image.tobytes()),size=list(image.size)))
 for name,data in prepared.items():
  if '/tools/' in name: continue
  records.append(dict(path=name,sha256=digest(data),bytes=len(data),id='A-native-sharing-'+Path(name).name,type='animation' if name.endswith('.tgs') else 'animation-atlas',required=True,source=source,source_evidence=f'Telegram Desktop {TD} window_peer_menu.cpp ShowDisableSharingBox/stop.tgs; rlottie {RL}',status='reused',handling_decision='Preserve original compressed animation; render all90frames at120px/1x/2x/3x without tint or cropping.',implementation_target='client/src/app_desktop/assets/native/'+name))
 icons=json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text())
 for key,name in (('header_share_on','menu/share_on.svg'),('sharing_no_save','menu/download_off.svg')):
  source_icon='Telegram/Resources/icons/'+name;data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source_icon]);path='icons/'+name;prepared[path]=data;icons[key]=name
  records.append(dict(path=path,sha256=digest(data),bytes=len(data),id='A-native-sharing-'+key,type='icon-svg',required=True,source=source_icon,source_sha256=digest(data),source_evidence=f'Telegram Desktop {TD} window_peer_menu.cpp ShowDisableSharingBox/menuIconDownloadOff/menuIconShareOn',status='reused',handling_decision='Preserve original SVG bytes;native24px canvas.',implementation_target='client/src/app_desktop/assets/native/'+path))
 owned=set(prepared); first=next((i for i,entry in enumerate(manifest['assets']) if entry['path'] in owned),len(manifest['assets'])); original=[entry for entry in manifest['assets'] if entry['path'] not in owned]; insert=sum(entry['path'] not in owned for entry in manifest['assets'][:first]); manifest['assets']=original[:insert]+records+original[insert:]; manifest['asset_count']=len(manifest['assets']); assert manifest['asset_count']==788
 prepared['icon-map.json']=(json.dumps(icons,indent=2)+'\n').encode()
 notice=(desktop_asset_path(TARGET, 'NOTICE.md')).read_text()
 if '## Sharing controls artwork' not in notice: notice+='\n## Sharing controls artwork\n\nOriginal stop.tgs and menu/share_on.svg/menu/download_off.svg masks from the pinned Telegram Desktop resource bundle. All90 animation frames rendered at120px and1x/2x/3x with the pinned desktop-app/rlottie renderer; original RGBA and alpha preserved. Source animation, renderer/recipe hashes and pixel hashes are recorded in sharing/provenance.json. Renderer tools are build-only; original Telegram resource licensing remains unchanged.\n'
 prepared['NOTICE.md']=notice.encode()
 prepared['sharing/provenance.json']=(json.dumps(provenance,indent=2)+'\n').encode()
 support={entry['path']:entry for entry in manifest['support_files']}
 for name in ('NOTICE.md','icon-map.json'): support[name]=dict(path=name,sha256=digest(prepared[name]))
 for name in ('sharing/provenance.json','sharing/tools/export.cpp','sharing/tools/CMakeLists.txt'):
  support[name]=dict(path=name,sha256=digest(prepared[name] if name in prepared else (desktop_asset_path(TARGET, name)).read_bytes()))
 manifest['support_files']=list(support.values()); assert len(support)==22
 prepared['manifest.json']=(json.dumps(manifest,indent=2)+'\n').encode()
 if args.verify_only:
  for name,data in prepared.items(): assert (desktop_asset_path(TARGET, name)).read_bytes()==data,name
  print('Verified676 assets/22support; original90-frame sharing animation and2 original sharing masks at1x/2x/3x'); return 0
 for name,data in prepared.items(): (desktop_asset_path(TARGET, name)).parent.mkdir(parents=True,exist_ok=True); (desktop_asset_path(TARGET, name)).write_bytes(data)
 print('Imported original90-frame sharing animation and sharing masks;788 assets/22support'); return 0
if __name__=='__main__': raise SystemExit(main())
