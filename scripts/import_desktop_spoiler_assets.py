#!/usr/bin/env python3
"""Import/verify pinned native spoiler frames and their reproducible recipe."""
from pathlib import Path
import argparse,hashlib,json,os,struct,subprocess,tempfile,shutil

REPO=Path(__file__).resolve().parents[1]
OUTPUT=REPO/'client/src/app_desktop/assets/native/spoiler'
RECIPE=REPO/'scripts/native_spoiler_renderer'
PIN='caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
TD_PIN='bf4f714036f21c750d535dab199c811b3f9bfdd4'
SOURCE='ui/effects/spoiler_mess.cpp'
MARKERS=['struct SpoilerMessDescriptor','struct Particle','[[nodiscard]] SpoilerMessDescriptor DefaultDescriptorImage()','[[nodiscard]] SpoilerMessDescriptor DefaultDescriptorText()','[[nodiscard]] std::pair<float64, float64> RandomSpeed(','[[nodiscard]] Particle GenerateParticle(','[[nodiscard]] QImage GenerateSprite(','SpoilerMessCached GenerateSpoilerMess(']

def digest(path): return hashlib.sha256(path.read_bytes()).hexdigest()

def fragment(text,marker,semicolon=False):
    start=text.index(marker);brace=text.index('{',start);end=brace+1;depth=1
    while depth:
        depth+=(text[end]=='{')-(text[end]=='}');end+=1
    if semicolon:end=text.index(';',end)+1
    return text[start:end]

def png_size(path):
    data=path.read_bytes()
    if data[:8]!=b'\x89PNG\r\n\x1a\n' or data[12:16]!=b'IHDR':raise ValueError(f'not PNG: {path}')
    return list(struct.unpack('>II',data[16:24]))

def upstream_bytes(root,pin,path):
    if subprocess.check_output(['git','-C',str(root),'rev-parse','HEAD'],text=True).strip()!=pin:raise ValueError(f'upstream pin differs: {root}')
    data=subprocess.check_output(['git','-C',str(root),'show',pin+':'+path])
    working=(root/path).read_bytes()
    if path.endswith(('.cpp','.h','.svg')):
        if working.decode('utf-8-sig').replace('\r\n','\n')!=data.decode('utf-8-sig').replace('\r\n','\n'):raise ValueError(f'modified upstream text: {path}')
    elif working!=data:raise ValueError(f'modified upstream bytes: {path}')
    return data

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--lib-ui-root',type=Path,default=Path('D:/code/tdesktop-reference-v7.4.4/Telegram/lib_ui'))
    parser.add_argument('--reference-root',type=Path,default=Path('D:/code/tdesktop'))
    parser.add_argument('--renderer',type=Path)
    parser.add_argument('--qt-bin',type=Path,default=Path('C:/Qt/6.11.3/msvc2022_64/bin'))
    parser.add_argument('--verify-only',action='store_true')
    args=parser.parse_args();upstream=args.lib_ui_root/SOURCE
    pin=subprocess.check_output(['git','-C',str(args.lib_ui_root),'rev-parse','HEAD'],text=True).strip()
    if pin!=PIN:raise ValueError(f'lib_ui pin differs: {pin}')
    text=upstream_bytes(args.lib_ui_root,PIN,SOURCE).decode().replace('\r\n','\n');header=upstream_bytes(args.lib_ui_root,PIN,SOURCE[:-4]+'.h').decode().replace('\r\n','\n')
    fragments=[fragment(header if i==0 else text,m,i<2) for i,m in enumerate(MARKERS)]
    recipe=(RECIPE/'export.cpp').read_text(encoding='utf-8')
    if any(value not in recipe for value in fragments):raise ValueError('native generator functions changed in renderer')
    source_hash=hashlib.sha256(text.encode()).hexdigest()
    recipe_hashes={n:digest(RECIPE/n) for n in ['export.cpp','CMakeLists.txt']}
    expected={f'{kind}_spoiler_{dpr}.png':[1280*dpr,768*dpr] for kind in ('image','text') for dpr in range(1,4)}
    masks={};mask_provenance=[]
    for name,path in [('audio_once','chat/audio_once'),('menu_spoiler','menu/spoiler_on'),('menu_ttl','menu/auto_delete'),('menu_check','player/player_check')]:
        for suffix in ['', '@2x','@3x']:
            source=f'Telegram/Resources/icons/{path}{suffix}.png';target=f'{name}{suffix}.png';data=upstream_bytes(args.reference_root,TD_PIN,source);masks[target]=data;mask_provenance.append(dict(path=target,source=source,sha256=hashlib.sha256(data).hexdigest()))
    source='Telegram/Resources/icons/menu/quality_hd.svg';masks['menu_quality.svg']=upstream_bytes(args.reference_root,TD_PIN,source);mask_provenance.append(dict(path='menu_quality.svg',source=source,sha256=hashlib.sha256(masks['menu_quality.svg']).hexdigest()))
    if args.verify_only:
        manifest=json.loads((OUTPUT/'provenance.json').read_text(encoding='utf-8'))
        if manifest['lib_ui_commit']!=PIN or manifest['source_sha256']!=source_hash or manifest['recipe_sha256']!=recipe_hashes:raise ValueError('source/recipe provenance differs')
        if manifest['function_sha256']!=[hashlib.sha256(v.encode()).hexdigest() for v in fragments]:raise ValueError('function provenance differs')
        if manifest.get('tdesktop_commit')!=TD_PIN or manifest.get('source_masks')!=mask_provenance:raise ValueError('source mask provenance differs')
        for name,size in expected.items():
            if png_size(OUTPUT/name)!=size or digest(OUTPUT/name)!=manifest['files'][name]:raise ValueError(f'asset differs: {name}')
        for name,data in masks.items():
            if (OUTPUT/name).read_bytes()!=data or digest(OUTPUT/name)!=manifest['files'][name]:raise ValueError(f'original mask differs: {name}')
        if {p.name for p in OUTPUT.iterdir() if p.is_file()}!=set(expected)|set(masks)|{'provenance.json'}:raise ValueError('unrecorded spoiler asset')
    elif not args.renderer:
        parser.error('--renderer is required when importing')
    with tempfile.TemporaryDirectory(prefix='native-spoiler-') as temporary:
        if args.renderer:
            env=os.environ.copy();env['PATH']=str(args.qt_bin)+';'+env.get('PATH','')
            run=subprocess.run([str(args.renderer.resolve()),temporary],env=env,capture_output=True,text=True,encoding='utf-8',errors='replace');run.check_returncode()
            if 'qt compiled=6.11.3 runtime=6.11.3' not in run.stdout:raise ValueError('renderer Qt compile/runtime version differs')
            generated=Path(temporary)
            for name,size in expected.items():
                if png_size(generated/name)!=size:raise ValueError(f'renderer dimensions differ: {name}')
                if args.verify_only and digest(generated/name)!=digest(OUTPUT/name):raise ValueError(f'renderer pixels differ: {name}')
            if not args.verify_only:
                OUTPUT.mkdir(parents=True,exist_ok=True)
                for name in expected:shutil.copyfile(generated/name,OUTPUT/name)
                for name,data in masks.items():(OUTPUT/name).write_bytes(data)
                manifest=dict(schema='native-spoiler-frames/v1',lib_ui_commit=PIN,source=SOURCE,source_sha256=source_hash,function_sha256=[hashlib.sha256(v.encode()).hexdigest() for v in fragments],recipe_sha256=recipe_hashes,renderer_binary_sha256=digest(args.renderer),qt='6.11.3',seed=744,rng_adapter='mt19937 seed744, multiply-high unsigned32 bounded mapping; original BufferedRandom cache is replaced only for reproducible export',frames=60,frame_duration_ms=33,logical_tile=128,particle_count=3000,particle_fade_ms=[300,0,300],darken_alpha=32,files={n:digest(OUTPUT/n) for n in expected},license='https://github.com/desktop-app/legal/blob/master/LEGAL',pixel_acceptance='source generator/style functions preserved; no original-screenshot random-frame identity claim')
                manifest.update(text_particle_count=9000,text_particle_fade_ms=[200,200,200],text_particle_speed=[4,8],text_mask_darken_alpha=0);manifest.update(tdesktop_commit=TD_PIN,source_masks=mask_provenance);manifest['files'].update({n:digest(OUTPUT/n) for n in masks})
                (OUTPUT/'provenance.json').write_bytes((json.dumps(manifest,indent=2)+'\n').encode())
    print('[ok] native image/text spoiler source, recipe,6 DPR sheets and provenance'+(' (fresh renderer matched)' if args.renderer else ''))
    return 0

if __name__=='__main__':
    try:raise SystemExit(main())
    except (OSError,ValueError,KeyError,subprocess.CalledProcessError) as error:raise SystemExit('[FAIL] '+str(error))
