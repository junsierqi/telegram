"""Inspect fixed source-coordinate regions; this never accepts the whole UI.

Regions are declared before measurement and use identical normalized coordinates.
User identity, history and wallpaper are excluded from this component-only scope;
there is no auto-alignment, image registration, text mask or tolerance promotion.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path

if __package__:
    from .validate_desktop_image_diff import read_image, diff_images, _Image
else:
    from validate_desktop_image_diff import read_image, diff_images, _Image

if __package__:
    from .validate_desktop_reference_map import crop_image, normalize_reference, validate_capture_contract
else:
    from validate_desktop_reference_map import crop_image, normalize_reference, validate_capture_contract

if __package__:
    from .validate_desktop_gui_smoke import validate_native_capture_geometry
else:
    from validate_desktop_gui_smoke import validate_native_capture_geometry

REPO = Path(__file__).resolve().parent.parent
# PNG13 native2x client ->1x; source settingsButton40, iconLeft20/textLeft60,
# cover96, title56 and source section skips6. Rectangles stay fixed across runs.
REGIONS = (
    ('settings-header', (376, 30, 392, 56)),
    ('settings-navigation-icons', (392, 195, 36, 360)),
    ('settings-navigation-labels', (436, 195, 244, 360)),
    ('settings-scale-section', (376, 560, 392, 98)),
    ('settings-premium-icon', (396, 663, 24, 40)),
)

def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()

def crop(image, rect):
    return crop_image(image, x=rect[0], y=rect[1], width=rect[2], height=rect[3])

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--current', required=True, type=Path)
    parser.add_argument('--map', type=Path, default=REPO/'docs/architecture/desktop-reference-map.json')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--historical', action='store_true', help='before-image diagnostics only; never current-source acceptance')
    parser.add_argument('--strict', action='store_true', help='fail on any region outside unchanged strict original thresholds')
    args = parser.parse_args()
    if args.strict and args.historical:
        parser.error('historical images cannot provide current-source acceptance')
    if _Image is None:
        raise ValueError('Pillow is required for the declared2x reference normalization')
    mapping = json.loads(args.map.read_text(encoding='utf-8'))
    entry = next(item for item in mapping['states'] if item['state']=='settings-modal')
    validate_capture_contract(entry)
    if entry.get('alignment_status')!='verified':
        raise ValueError('component coordinates require an established native capture contract')
    manifest_path=args.current/'capture-manifest.json'
    manifest=json.loads(manifest_path.read_text(encoding='utf-8'))
    if manifest.get('schema')!='desktop-capture/v1' or manifest.get('settings_isolated') is not True:
        raise ValueError('missing structured isolated native capture provenance')
    if manifest.get('theme')!='light':
        raise ValueError('PNG13 is light; dark captures must not be compared against this reference')
    if manifest.get('reference_map_sha256')!=digest(args.map):
        raise ValueError('capture reference map no longer matches')
    image_path=args.current/Path(entry['generated']).name
    if manifest['screenshots'][image_path.name]['sha256']!=digest(image_path):
        raise ValueError('captured image bytes no longer match provenance')
    source_hashes=manifest.get('source_hashes')
    required_sources={'client/src/CMakeLists.txt','client/src/app_desktop/main.cpp','client/src/app_desktop/desktop_widgets.cpp','client/src/app_desktop/desktop_assets.cpp'}
    if not isinstance(source_hashes,dict) or not source_hashes or not required_sources.issubset({key.replace(chr(92),'/') for key in source_hashes}):
        raise ValueError('capture provenance omits required source inputs')
    if not args.historical:
        if manifest.get('binary_stale_source') is not False or digest(Path(manifest['binary']))!=manifest['binary_sha256']:
            raise ValueError('native binary has changed or was stale')
        for relative, expected in source_hashes.items():
            path=(REPO/relative).resolve()
            if not path.is_relative_to(REPO.resolve()) or digest(path)!=expected:
                raise ValueError('source changed after capture: '+relative)
    reference_path=(args.map.parent/entry['reference']).resolve()
    reference=normalize_reference(read_image(reference_path),entry['crop'],entry.get('reference_scale',1))
    current=read_image(image_path)
    geometry=manifest['screenshots'][image_path.name].get('native_geometry')
    ratio=1
    if geometry is not None:
        geometry_path=args.current/(image_path.stem+'.geometry.json')
        if digest(geometry_path)!=manifest['screenshots'][image_path.name].get('geometry_sha256') or json.loads(geometry_path.read_text(encoding='utf-8'))!=geometry:
            raise ValueError('native geometry bytes no longer match capture provenance')
        ratio=geometry.get('device_pixel_ratio')
        requested=manifest.get('requested_native_dpr')
        if requested is None and manifest.get('qt_platform')=='offscreen':
            requested=float(manifest.get('qt_scale_factor',1))
        validate_native_capture_geometry(geometry,[current.width,current.height],entry['capture']['viewport'],requested)
        if ratio!=1:
            # Explicit actualQt DPR: preserve rawPNG; normalize a comparison
            # copy with the same BOX filter used for the2x reference.
            current=normalize_reference(current,{'x':0,'y':0,'width':current.width,'height':current.height},1/ratio)
    elif not args.historical:
        raise ValueError('current source evidence requires actual Qt grab geometry')
    if (reference.width,reference.height)!=(current.width,current.height):
        raise ValueError('whole native viewport differs; regions cannot hide a dimension mismatch')
    report={'schema':'desktop-component-regions/v1','scope':'five fixed PNG13 static regions only',
            'whole_ui_accepted':False,'historical':args.historical,'native_device_pixel_ratio':ratio,
            'current_normalization':'BOX1/DPR comparison copy; raw capture unchanged' if ratio!=1 else 'none',
            'validation_type':'historical-image diagnostics' if args.historical else 'actual Qt fixture capture plus static-region comparison',
            'map_sha256':digest(args.map),'inspector_sha256':digest(Path(__file__)),'capture_manifest_sha256':digest(manifest_path),
            'reference_sha256':digest(reference_path),'current_sha256':digest(image_path),
            'binary_sha256':manifest['binary_sha256'],
            'excluded':'account identity/avatar; shell/history/wallpaper; other states. No claim about excluded UI.',
            'thresholds':{'max_changed_pct':0.02,'max_avg_pixel_delta':0.5,'max_pixel_delta':16},'regions':[]}
    canvas=_Image.new('RGB',(1228,1110),'#dddddd')
    from PIL import ImageDraw, ImageChops
    draw=ImageDraw.Draw(canvas); y=0
    for name,rect in REGIONS:
        expected,observed=crop(reference,rect),crop(current,rect)
        changed,pct,average,maximum=diff_images(expected,observed)
        passed=pct<=0.02 and average<=0.5 and maximum<=16
        report['regions'].append({'id':name,'rect':list(rect),'changed_pixels':changed,'changed_pct':pct,
                                  'avg_pixel_delta':average,'max_pixel_delta':maximum,'strict_region_passed':passed})
        print(f'[region] {name}: changed={pct:.4f}% avg={average:.6f} max={maximum} strict={passed}')
        draw.text((8,y+3),name+' | reference / current / absolute difference',fill='black');y+=22
        left=_Image.frombytes('RGBA',(expected.width,expected.height),expected.rgba).convert('RGB')
        right=_Image.frombytes('RGBA',(observed.width,observed.height),observed.rgba).convert('RGB')
        canvas.paste(left,(8,y));canvas.paste(right,(418,y));canvas.paste(ImageChops.difference(left,right),(828,y));y+=expected.height+10
    report['strict_regions_passed']=sum(region['strict_region_passed'] for region in report['regions'])
    report['result']='REGIONS_PASS' if report['strict_regions_passed']==len(REGIONS) and not args.historical else 'UNACCEPTED_REGIONS'
    args.output.mkdir(parents=True,exist_ok=True)
    canvas.crop((0,0,canvas.width,y)).save(args.output/'regions.png')
    (args.output/'report.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print('[DIAGNOSTIC] component comparison only; full UI pixel acceptance is unchanged and not granted')
    return int(args.strict and report['result']!='REGIONS_PASS')

if __name__=='__main__':
    try:
        raise SystemExit(main())
    except (OSError,ValueError,KeyError,TypeError,StopIteration) as error:
        print('[FAIL] component inspection unavailable:',error)
        raise SystemExit(1)
