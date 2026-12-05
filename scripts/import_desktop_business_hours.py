"""Reproduce pinned Business Hours labels, styles and all original animation frames."""
from pathlib import Path
import argparse,gzip,hashlib,json,os,re,subprocess,tempfile
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT=Path(__file__).resolve().parents[1]
TARGET=ROOT/'client/src/app_desktop/assets/application/business'
TD='bf4f714036f21c750d535dab199c811b3f9bfdd4'
RL='8c69fc20cf2e150db304311f1233a4b55a8892d7'
RENDERER=Path.home()/'AppData/Local/CodexTelegramUiArchives/business-hours-renderer/out/Release/native_security_frames.exe'
RENDERER_REPO=ROOT/'artifacts/native-source-cache/rlottie-contact/source'
digest=lambda data:hashlib.sha256(data).hexdigest()

def generate(reference,renderer=RENDERER,renderer_repo=RENDERER_REPO):
    for repo,pin in ((reference,TD),(renderer_repo,RL)):
        assert subprocess.check_output(['git','-C',str(repo),'rev-parse','HEAD'],text=True).strip()==pin
        subprocess.run(['git','-C',str(repo),'diff','--quiet','HEAD'],check=True)
    inputs={}
    def read(name):
        data=subprocess.check_output(['git','-C',str(reference),'show',TD+':'+name])
        assert (reference/name).read_bytes().replace(b'\r\n',b'\n')==data.replace(b'\r\n',b'\n'),name
        inputs[name]=digest(data);return data
    lang=read('Telegram/Resources/langs/lang.strings').decode('utf-8-sig')
    strings={k:json.loads('"'+v+'"')for k,v in re.findall(r'"([\w#]+)"\s*=\s*"((?:\\.|[^"\\])*)";',lang)}
    source=read('Telegram/SourceFiles/settings/business/settings_working_hours.cpp').decode()
    read('Telegram/SourceFiles/data/business/data_business_common.cpp')
    read('Telegram/SourceFiles/data/business/data_business_common.h')
    read('Telegram/SourceFiles/boxes/peers/edit_peer_members.style')
    read('Telegram/SourceFiles/info/info.style')
    lib_ui='caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
    for name in ['ui/layers/layers.style','ui/widgets/widgets.style','ui/basic.style']:
        inputs['lib_ui:'+name]=digest(subprocess.check_output(['git','-C',str(reference/'Telegram/lib_ui'),'show',lib_ui+':'+name]))
    settings=read('Telegram/SourceFiles/settings/settings.style').decode()
    for part in ['EditDayBox','EditTimeBox','ChooseTimezoneBox','ReplaceDayIntervals','8 * 3600, 20 * 3600']:
        assert part in source,part
    assert 'height: 40px;' in settings.split('settingsWorkingHoursWeek:',1)[1].split('}',1)[0]
    keys=sorted(set(re.findall(r'tr::(lng_\w+)',source)))
    labels={key:strings[key]for key in keys}
    animation='Telegram/Resources/animations/hours.tgs';tgs=read(animation);raw=gzip.decompress(tgs);doc=json.loads(raw)
    assert doc['fr']==60 and doc['w']==doc['h']==512 and doc.get('ip',0)==0
    frames=int(doc['op']);assert 0<frames<=240
    tools=ROOT/'tools/desktop_assets/security'
    catalog=dict(schema='desktop-business-hours/v1',tdesktop_commit=TD,lib_ui_commit=lib_ui,rlottie_commit=RL,inputs=inputs,labels=labels,
        layout=dict(illustration=100,illustration_padding=[0,15,0,5],about_padding=[22,0,22,17],week_height=40,week_padding=[22,4,22,4],toggle_width=70,toggle_skip=20,toggle_border=2,box_width=364,box_title_height=48,picker_height=200,picker_item_height=40),
        intervals=dict(day_minutes=1440,week_minutes=10080,next_day_max_minutes=360,default_interval=[480,1200],minimum_gap=1),
        animation=dict(source=animation,source_sha256=digest(tgs),json_sha256=digest(raw),frames=frames,fps=60,columns=20,atlases=[]),
        renderer_tools={name:digest((tools/name).read_bytes())for name in ['export.cpp','CMakeLists.txt']})
    payload={'hours.tgs':tgs};env=os.environ.copy();env['PATH']='C:/Qt/6.11.3/msvc2022_64/bin;'+str(renderer.parent)+';'+env.get('PATH','')
    with tempfile.TemporaryDirectory(prefix='business-hours-')as temp:
        folder=Path(temp);(folder/'hours.json').write_bytes(raw)
        subprocess.run([str(renderer),str(folder/'hours.json'),str(folder),'hours'],env=env,capture_output=True,check=True,timeout=120)
        for scale in [1,2,3]:
            name=f'hours@{scale}x.png';data=(folder/name).read_bytes();image=Image.open(folder/name).convert('RGBA')
            assert image.size==(2000*scale,((frames+19)//20)*100*scale) and image.getchannel('A').getextrema()[1]>0
            payload[name]=data;catalog['animation']['atlases'].append(dict(path=name,scale=scale,sha256=digest(data),rgba_sha256=digest(image.tobytes()),size=list(image.size)))
    payload['catalog.json']=(json.dumps(catalog,ensure_ascii=False,indent=2)+'\n').encode()
    payload['NOTICE.md']=(f'# Business Hours artwork\n\nOriginal Telegram Desktop resources at {TD};GPL-3.0-or-later.\nAll original hours.tgs frames rendered without recoloring or cropping at100px and1x/2x/3x with desktop-app/rlottie {RL}.\nShared renderer source: ../security/tools/export.cpp and CMakeLists.txt.\nSource inputs,raw TGS,renderer recipes and atlas/RGBA hashes are recorded in catalog.json.\nSee https://github.com/telegramdesktop/tdesktop/blob/{TD}/LEGAL.\n').encode()
    return payload

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--reference-root',type=Path,required=True)
    parser.add_argument('--renderer',type=Path,default=RENDERER);parser.add_argument('--renderer-repo',type=Path,default=RENDERER_REPO);parser.add_argument('--verify-only',action='store_true');args=parser.parse_args()
    payload=generate(args.reference_root,args.renderer,args.renderer_repo)
    if args.verify_only:
        assert {p.name for p in TARGET.iterdir()if p.is_file()}==set(payload)
        for name,data in payload.items():assert (desktop_asset_path(TARGET, name)).read_bytes()==data,name
    else:
        TARGET.mkdir(parents=True,exist_ok=True)
        for name,data in payload.items():(desktop_asset_path(TARGET, name)).write_bytes(data)
    print('PASS'if args.verify_only else'Imported','Business Hours original labels/styles/allframes/three scales;source-only')
if __name__=='__main__':
    if __package__:
        from .import_desktop_business_catalog import main as configuration_main
    else:
        from import_desktop_business_catalog import main as configuration_main
    configuration_main()
