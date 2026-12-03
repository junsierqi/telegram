"""Import pinned QR gift-empty artwork and reproducible original animation frames."""
from pathlib import Path
import argparse,gzip,hashlib,json,os,subprocess,tempfile
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path, catalog_file_names
else:
    from desktop_asset_paths import desktop_asset_path, catalog_file_names

ROOT=Path(__file__).resolve().parents[1]
TARGET=ROOT/'client/src/app_desktop/assets/application/peer_qr'
TD='bf4f714036f21c750d535dab199c811b3f9bfdd4'
RL='8c69fc20cf2e150db304311f1233a4b55a8892d7'
def digest(data):return hashlib.sha256(data).hexdigest()
def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('--reference-root',type=Path,required=True)
 p.add_argument('--renderer-repo',type=Path,required=True)
 p.add_argument('--renderer',type=Path,required=True)
 p.add_argument('--verify-only',action='store_true')
 args=p.parse_args()
 for repo,pin in [(args.reference_root,TD),(args.renderer_repo,RL)]:
  assert subprocess.check_output(['git','-C',str(repo),'rev-parse','HEAD'],text=True).strip()==pin
  subprocess.run(['git','-C',str(repo),'diff','--quiet','HEAD'],check=True)
 source='Telegram/Resources/animations/dog_empty.tgs'
 tgs=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source])
 raw=gzip.decompress(tgs);doc=json.loads(raw)
 assert tuple(doc[k]for k in ['w','h','fr','ip','op'])==(512,512,60,60,240)
 consumer='Telegram/SourceFiles/ui/effects/peer_qr_gifts_panel.cpp'
 consumed=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+consumer])
 assert b'u"dog_empty"_q' in consumed
 payload={'dog_empty.tgs':tgs};atlases=[]
 env=os.environ.copy();env['PATH']='C:/Qt/6.11.3/msvc2022_64/bin;'+str(args.renderer_repo.parent/'build/out/Release')+';'+env.get('PATH','')
 with tempfile.TemporaryDirectory(prefix='qr-original-dog-')as temporary:
  folder=Path(temporary);(folder/'dog.json').write_bytes(raw)
  subprocess.run([str(args.renderer.resolve()),str(folder/'dog.json'),str(folder)],env=env,capture_output=True,check=True,timeout=120)
  for scale in (1,2,3):
   name=f'dog_empty@{scale}x.png';data=(folder/name).read_bytes();image=Image.open(folder/name).convert('RGBA');assert image.size==(2400*scale,480*scale)
   payload[name]=data;atlases.append(dict(path=name,scale=scale,sha256=digest(data),rgba_sha256=digest(image.tobytes()),size=list(image.size)))
 tools={name:digest((desktop_asset_path(TARGET, name)).read_bytes())for name in ['tools/export.cpp','tools/CMakeLists.txt']}
 manifest=dict(schema='native-peer-qr-art/v1',tdesktop_commit=TD,rlottie_commit=RL,source=source,source_sha256=digest(tgs),json_sha256=digest(raw),consumer=consumer,consumer_sha256=digest(consumed),frame_count=180,first_frame=60,last_frame_exclusive=240,frame_rate=60,logical_canvas=[80,80],atlas_grid=[30,6],tools=tools,atlases=atlases)
 payload['manifest.json']=(json.dumps(manifest,indent=2)+'\n').encode()
 payload['NOTICE.md']=(f'# Peer QR artwork\n\nOriginal Telegram Desktop dog_empty.tgs at {TD}, consumed by peer_qr_gifts_panel.cpp. GPL-3.0-or-later; see https://github.com/telegramdesktop/tdesktop/blob/{TD}/LEGAL.\n\nThe original180 frames (source in-point60, out-point240) are rendered unchanged at80px and DPR1/2/3 using pinned desktop-app/rlottie {RL}. No tint, cropping or timing changes. Source, consumer, renderer tools and PNG/RGBA hashes are recorded in manifest.json. Tools are build-only.\n').encode()
 if args.verify_only:
  expected=set(payload)|set(tools)
  assert catalog_file_names(TARGET)==expected
  for name,data in payload.items():assert (desktop_asset_path(TARGET, name)).read_bytes()==data,name
 else:
  for name,data in payload.items():(desktop_asset_path(TARGET, name)).write_bytes(data)
 print(('Verified'if args.verify_only else'Imported')+' original QR gift-empty dog animation:180frames/60fps/80px/DPR1..3; source RGBA preserved')
if __name__=='__main__':main()
