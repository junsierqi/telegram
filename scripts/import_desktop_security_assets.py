"""Reproduce current Telegram settings security illustrations with pinned rlottie."""
from pathlib import Path
import argparse,gzip,hashlib,json,os,subprocess,tempfile
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT=Path(__file__).resolve().parents[1]
TARGET=ROOT/'client/src/app_desktop/assets/application/security'
TD='bf4f714036f21c750d535dab199c811b3f9bfdd4'
RL='8c69fc20cf2e150db304311f1233a4b55a8892d7'
NAMES=('local_passcode_enter','cloud_password/intro','cloud_password/password_input','cloud_password/hint','cloud_password/email')
digest=lambda data:hashlib.sha256(data).hexdigest()

def main():
 p=argparse.ArgumentParser(description=__doc__)
 for name in ('reference-root','renderer','renderer-repo','qt-bin'):p.add_argument('--'+name,required=True,type=Path)
 p.add_argument('--verify-only',action='store_true');a=p.parse_args()
 for repository,pin in ((a.reference_root,TD),(a.renderer_repo,RL)):
  assert subprocess.check_output(['git','-C',str(repository),'rev-parse','HEAD'],text=True).strip()==pin
  subprocess.run(['git','-C',str(repository),'diff','--quiet','HEAD'],check=True)
 payload={};animations=[];consumers=[]
 for path,needle in {
  'Telegram/SourceFiles/settings/sections/settings_privacy_security.cpp':'LocalPasscodeCreateId()',
  'Telegram/SourceFiles/settings/sections/settings_local_passcode.cpp':'local_passcode_enter',
  'Telegram/SourceFiles/settings/cloud_password/settings_cloud_password_common.cpp':'cloud_password/intro',
  'Telegram/SourceFiles/settings/settings.style':'settingLocalPasscodeIconPadding: margins(0px, 19px, 0px, 5px)',
 }.items():
  data=subprocess.check_output(['git','-C',str(a.reference_root),'show',TD+':'+path]);assert needle in data.decode();assert (a.reference_root/path).read_text(encoding='utf-8-sig')==data.decode().replace('\r\n','\n');consumers.append(dict(path=path,sha256=digest(data)))
 tools={name:digest((desktop_asset_path(TARGET, 'tools', name)).read_bytes()) for name in ('export.cpp','CMakeLists.txt')}
 env=os.environ.copy();env['PATH']=str(a.qt_bin)+';'+str(a.renderer.resolve().parent)+';'+env.get('PATH','')
 with tempfile.TemporaryDirectory(prefix='native-security-') as temporary:
  folder=Path(temporary)
  for name in NAMES:
   key=name.replace('/','_');source='Telegram/Resources/animations/'+name+'.tgs';data=subprocess.check_output(['git','-C',str(a.reference_root),'show',TD+':'+source]);assert (a.reference_root/source).read_bytes()==data
   raw=gzip.decompress(data);doc=json.loads(raw);assert doc['fr']==60 and doc['w']==doc['h']==512 and doc.get('ip',0)==0
   count=int(doc['op']);assert 0<count<=240;payload[key+'.tgs']=data;(folder/(key+'.json')).write_bytes(raw)
   result=subprocess.run([str(a.renderer.resolve()),str(folder/(key+'.json')),str(folder),key],env=env,check=True,capture_output=True,text=True,timeout=120)
   entry=dict(key=key,source=source,source_sha256=digest(data),json_sha256=digest(raw),frames=count,frame_rate=60,logical_canvas=[100,100],grid=[20,(count+19)//20],atlases=[])
   for scale in (1,2,3):
    filename=f'{key}@{scale}x.png';content=(folder/filename).read_bytes();im=Image.open(folder/filename).convert('RGBA');assert im.size==(2000*scale,entry['grid'][1]*100*scale);assert im.getchannel('A').getextrema()[1]>0
    payload[filename]=content;entry['atlases'].append(dict(path=filename,scale=scale,sha256=digest(content),rgba_sha256=digest(im.tobytes()),pixel_size=list(im.size)))
   animations.append(entry);print(key,result.stdout.strip(),flush=True)
 payload['manifest.json']=(json.dumps(dict(schema='native-security-settings/v1',tdesktop_commit=TD,rlottie_commit=RL,tools=tools,source_consumers=consumers,animations=animations),indent=2)+'\n').encode()
 payload['NOTICE.md']=(f'# Security settings artwork\n\nOriginal Telegram Desktop resources at {TD}; GPL-3.0-or-later.\nAll original frames rendered at100px and1x/2x/3x with desktop-app/rlottie {RL}.\nOriginal compressed bytes,renderer sources,recipes and RGBA hashes retained;no recoloring or cropping.\nSee https://github.com/telegramdesktop/tdesktop/blob/{TD}/LEGAL.\n').encode()
 if a.verify_only:
  actual={x.relative_to(TARGET).as_posix() for x in TARGET.rglob('*') if x.is_file() and not x.is_relative_to(desktop_asset_path(TARGET, 'tools'))};assert actual==set(payload)
  for name,data in payload.items():assert (desktop_asset_path(TARGET, name)).read_bytes()==data,name
 else:
  for name,data in payload.items():(desktop_asset_path(TARGET, name)).write_bytes(data)
 print('Verified' if a.verify_only else 'Imported',len(animations),'current security animations,all source frames and three scales.')

if __name__=='__main__':main()
