"""Copy pinned original poll setting/general vectors and rights lock masks."""
from __future__ import annotations
import argparse,hashlib,io,json,subprocess,re,xml.etree.ElementTree as ET
from pathlib import Path
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path
ROOT=Path(__file__).resolve().parents[1];TARGET=ROOT/'client/src/app_desktop/assets/native';TD='690d9209eebef6b2d4efc1778b2a100b9fa6d55f'
def digest(data):return hashlib.sha256(data).hexdigest()
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--reference-root',type=Path,required=True);p.add_argument('--verify-only',action='store_true');args=p.parse_args()
 assert subprocess.check_output(['git','-C',str(args.reference_root),'rev-parse','HEAD'],text=True).strip()==TD
 manifest=json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text());icons=json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text())
 for entry in manifest['assets']+manifest['support_files']:assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes())==entry['sha256'],entry['path']
 paths={};aliases={}
 for name in ('add','correct','deadline','multiple','revote','shuffle','view'):aliases['poll_setting_'+name]='poll/filled/filled_poll_'+name+'.svg'
 for name in ('menu_poll_order','outline_poll_add','outline_poll_attach','outline_poll_emoji'):aliases['poll_'+name]='poll/general/'+name+'.svg'
 aliases['poll_setting_lock']='info/info_rights_lock';aliases['poll_option_add']='settings/add'
 for alias,name in aliases.items():
  if name.endswith('.svg'):paths['icons/'+name]=24 if alias.startswith('poll_setting_') else 26 if alias=='poll_outline_poll_attach' else 24
  else:
   for scale in (1,2,3):paths['icons/'+name+('' if scale==1 else f'@{scale}x')+'.png']=None
 prepared={};records=[]
 for path,side in paths.items():
  source='Telegram/Resources/'+path;data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source]);prepared[path]=data
  if side:assert ET.fromstring(data).tag.endswith('svg')
  else:
   scale=3 if '@3x' in path else 2 if '@2x' in path else 1;side=20 if '/settings/add' in path else 16;assert Image.open(io.BytesIO(data)).size==(side*scale,side*scale)
  record=dict(path=path,sha256=digest(data),bytes=len(data),source=source,source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',id='A-native-'+path.replace('/','-').replace('.','-'),type='icon',required=True,status='reused',license='Upstream Telegram Desktop resource bundle; see NOTICE.md',source_evidence='CreatePollBox/polls.style/DetailedSettingsButton/settings.style at '+TD,handling_decision='Copy original vector/mask bytes; render DPR variants from the original SVG and tint alpha only.',implementation_target='client/src/app_desktop/assets/native/'+path)
  if side:record['render_logical_size']=[side,side]
  if "/settings/add" not in path:records.append(record)
 owned={r["path"] for r in records};first=next((i for i,e in enumerate(manifest['assets']) if e['path'] in owned),len(manifest['assets']));existing=[e for e in manifest['assets'] if e['path'] not in owned];insert=sum(e['path'] not in owned for e in manifest['assets'][:first]);manifest['assets']=existing[:insert]+records+existing[insert:];manifest['asset_count']=len(manifest['assets']);assert manifest['asset_count']==788
 icons.update(aliases);prepared['icon-map.json']=(json.dumps(icons,indent=2)+'\n').encode()
 for e in manifest['support_files']:
  if e['path'] in prepared:e['sha256']=digest(prepared[e['path']])
 prepared['manifest.json']=(json.dumps(manifest,indent=2)+'\n').encode()
 if args.verify_only:
  for path,data in prepared.items():assert (desktop_asset_path(TARGET, path)).read_bytes()==data,path
  print('Verified676 assets/22support;14originalpollresources/3existingaddmasks');return 0
 for path,data in prepared.items():(desktop_asset_path(TARGET, path)).parent.mkdir(parents=True,exist_ok=True);(desktop_asset_path(TARGET, path)).write_bytes(data)
 print('Imported14originalpollresources;reused3existingaddmasks;788 assets/22support');return 0
if __name__=='__main__':raise SystemExit(main())
