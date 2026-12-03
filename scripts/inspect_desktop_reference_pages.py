"""Build labeled review copies of every mapped native reference/current page.

These thumbnails aid manual inspection only. Raw images and the strict parity
thresholds remain unchanged; unknown original geometry is never accepted.
"""
from __future__ import annotations
import argparse, hashlib, json
from pathlib import Path
from PIL import Image, ImageDraw

if __package__:
    from .validate_desktop_image_diff import read_image
else:
    from validate_desktop_image_diff import read_image

if __package__:
    from .validate_desktop_reference_map import normalize_reference, crop_image, validate_capture_contract
else:
    from validate_desktop_reference_map import normalize_reference, crop_image, validate_capture_contract

REPO=Path(__file__).resolve().parent.parent

def digest(path): return hashlib.sha256(path.read_bytes()).hexdigest()

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--current',required=True,type=Path)
    parser.add_argument('--output',required=True,type=Path)
    parser.add_argument('--map',type=Path,default=REPO/'docs/architecture/desktop-reference-map.json')
    args=parser.parse_args()
    mapping=json.loads(args.map.read_text(encoding='utf-8'))
    manifest=json.loads((args.current/'capture-manifest.json').read_text(encoding='utf-8'))
    if manifest.get('settings_isolated') is not True or manifest.get('binary_stale_source') is not False:
        raise ValueError('current source review requires an isolated non-stale capture')
    if digest(Path(manifest['binary']))!=manifest['binary_sha256'] or digest(args.map)!=manifest['reference_map_sha256']:
        raise ValueError('current binary or reference map changed')
    for name,expected in manifest['source_hashes'].items():
        path=(REPO/name).resolve()
        if not path.is_relative_to(REPO.resolve()) or digest(path)!=expected: raise ValueError('source changed after capture: '+name)
    args.output.mkdir(parents=True,exist_ok=True)
    records=[]; pairs=[]
    for entry in mapping['states']:
        validate_capture_contract(entry)
        source=(args.map.parent/entry['reference']).resolve(); current=args.current/Path(entry['generated']).name
        if digest(current)!=manifest['screenshots'][current.name]['sha256']: raise ValueError('capture bytes changed: '+current.name)
        original=read_image(source)
        normalized=normalize_reference(original,entry['crop'],entry.get('reference_scale',1)) if entry.get('alignment_status')=='verified' else crop_image(original,**entry['crop'])
        left=Image.frombytes('RGBA',(normalized.width,normalized.height),normalized.rgba).convert('RGB')
        right=Image.open(current).convert('RGB')
        panel=Image.new('RGB',(1240,530),'#ededed'); draw=ImageDraw.Draw(panel)
        draw.text((12,8),entry['state']+' | original geometry: '+entry.get('alignment_status','unverified'),fill='black')
        for offset,label,picture in [(12,'ORIGINAL',left),(632,'CURRENT',right)]:
            draw.text((offset,30),label+' '+str(picture.size),fill='black')
            picture.thumbnail((596,468),Image.Resampling.LANCZOS)
            panel.paste(picture,(offset,54))
        panel.save(args.output/(entry['state']+'.png'))
        small=panel.copy();small.thumbnail((744,318),Image.Resampling.LANCZOS);pairs.append(small)
        records.append({'state':entry['state'],'source_sha256':digest(source),'current_sha256':digest(current),'original_alignment':entry.get('alignment_status'),'manual_review':'pending','ui_acceptance':False})
    for start in range(0,len(pairs),6):
        sheet=Image.new('RGB',(1488,954),'white')
        for i,pair in enumerate(pairs[start:start+6]): sheet.paste(pair,((i%2)*744,(i//2)*318))
        sheet.save(args.output/('overview-'+str(start//6+1)+'.png'))
    report={'schema':'desktop-reference-page-review/v1','purpose':'manual diagnostic thumbnails; no pixel acceptance','binary_sha256':manifest['binary_sha256'],'states':records,'all_ui_accepted':False}
    (args.output/'review.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print('Created',len(records),'labeled reference/current page pairs; every review remains pending until inspected')
    return 0

if __name__=='__main__': raise SystemExit(main())
