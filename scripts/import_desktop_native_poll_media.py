"""Copy pinned original poll-media preview/replace/edit/document masks."""
from __future__ import annotations
import argparse,hashlib,io,json,subprocess
from pathlib import Path
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path
ROOT=Path(__file__).resolve().parents[1]
TARGET=ROOT/'client/src/app_desktop/assets/native'
TD='690d9209eebef6b2d4efc1778b2a100b9fa6d55f'
def digest(data): return hashlib.sha256(data).hexdigest()
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--reference-root',type=Path,required=True);p.add_argument('--verify-only',action='store_true');args=p.parse_args()
 assert subprocess.check_output(['git','-C',str(args.reference_root),'rev-parse','HEAD'],text=True).strip()==TD
 manifest=json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text())
 for entry in manifest['assets']+manifest['support_files']: assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes())==entry['sha256'],entry['path']
 prepared={};records=[]
 for name,size in (('mediaview/views',24),('chat/input_replace',24),('mediaview/draw',20),('mediaview/file_corner',25)):
  for scale in (1,2,3):
   suffix='' if scale==1 else f'@{scale}x';path=f'icons/{name}{suffix}.png';source='Telegram/Resources/'+path
   data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source]);image=Image.open(io.BytesIO(data));assert image.size==((size or 12)*scale,(size or 8)*scale),image.size
   prepared[path]=data;records.append(dict(path=path,sha256=digest(data),bytes=len(data),source=source,source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',id=f'A-native-poll-media-{name.replace("/","-")}-{scale}x',type='icon-mask',required=True,status='reused',license='Upstream Telegram Desktop resource bundle; see NOTICE.md',source_evidence='PollMediaButton/ShowPollMediaPreview/DocumentGenericPreview/media_view.style: '+source,handling_decision='Copy original PNG dimensions and alpha unchanged; menu edit uses the source2/3px icon offset and document corner is composited with the original palette roles.',implementation_target='client/src/app_desktop/assets/native/'+path))
 owned=set(prepared);first=next((i for i,entry in enumerate(manifest['assets']) if entry['path'] in owned),len(manifest['assets']));existing=[entry for entry in manifest['assets'] if entry['path'] not in owned];insert=sum(entry['path'] not in owned for entry in manifest['assets'][:first]);manifest['assets']=existing[:insert]+records+existing[insert:];manifest['asset_count']=len(manifest['assets']);assert manifest['asset_count']==788
 icons=json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text());icons.update(poll_media_view='mediaview/views',poll_media_replace='chat/input_replace',poll_media_edit='mediaview/draw',poll_file_corner='mediaview/file_corner');prepared['icon-map.json']=(json.dumps(icons,indent=2)+'\n').encode()
 for entry in manifest['support_files']:
  if entry['path'] in prepared: entry['sha256']=digest(prepared[entry['path']])
 prepared['manifest.json']=(json.dumps(manifest,indent=2)+'\n').encode()
 if args.verify_only:
  for path,data in prepared.items(): assert (desktop_asset_path(TARGET, path)).read_bytes()==data,path
  print('Verified788 assets/22support;12original poll-media masks');return 0
 for path,data in prepared.items(): (desktop_asset_path(TARGET, path)).parent.mkdir(parents=True,exist_ok=True);(desktop_asset_path(TARGET, path)).write_bytes(data)
 print('Imported12original poll-media masks;788 assets/22support');return 0
if __name__=='__main__':raise SystemExit(main())
