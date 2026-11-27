"""Check the pinned Premium content and source masks without a server."""
from __future__ import annotations
import argparse,base64,io,json,subprocess
from pathlib import Path
from PIL import Image
from import_desktop_premium_catalog import ROOT,TARGET,COMMIT,generate

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root',required=True,type=Path)
    args=parser.parse_args()
    assert subprocess.check_output(['git','-C',str(args.reference_root),'rev-parse','HEAD'],text=True).strip()==COMMIT
    data=(TARGET/'catalog.json').read_bytes()
    assert data==generate(args.reference_root),'original source content changed'
    value=json.loads(data);rows=value['features'];assert len(rows)==22
    assert [row['id'] for row in rows[:5]]==['stories','more_upload','double_limits','last_seen','voice_to_text']
    assert [row['id'] for row in rows if row['new_badge']]==['ai_compose','rich_formatting']
    assert all(row['title'] and row['about'] and '{' not in row['about'] for row in rows)
    masks=0
    for layers in value['masks'].values():
        for layer in layers:
            if 'svg' in layer:
                assert b'<svg' in base64.b64decode(layer['svg']);continue
            for scale,encoded in enumerate(layer['png'],1):
                image=Image.open(io.BytesIO(base64.b64decode(encoded))).convert('RGBA')
                assert image.size==(24*scale,24*scale),(layer['source'],image.size)
                pixels=image.get_flattened_data() if hasattr(image,'get_flattened_data') else image.getdata()
                coverage=[round((r*11+g*16+b*5)/32)*a//255 for r,g,b,a in pixels]
                assert min(coverage)==0 and max(coverage)>240,layer['source']
                masks+=1
    assert value['source_inputs'] and all(len(h)==64 for h in value['source_inputs'].values())
    print('PASS Premium22 original entries,',masks,'native masks, badges and source catalog provenance; source-only')

if __name__=='__main__':main()
