"""Check the pinned Premium content and source masks without a server."""
from __future__ import annotations
import argparse,base64,io,json,subprocess
from pathlib import Path
from PIL import Image
if __package__:
    from .import_desktop_premium_catalog import ROOT, TARGET, COMMIT, generate
else:
    from import_desktop_premium_catalog import ROOT, TARGET, COMMIT, generate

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
    assert len(value['preview_order'])==19 and len(set(value['preview_order']))==19
    assert not set(value['preview_order'])&{'stories','double_limits','business'}
    assert [len(value['details'][name]['rows'])for name in ['double_limits','stories','business']]==[11,7,9]
    business=value['business'];assert len(business['features'])==9
    assert [row['id']for row in business['features']]==business['preview_order']==[row['id']for row in value['details']['business']['rows']]
    assert business['always_available']==['business_bots'] and business['top_skip']==14 and business['cover_height']==202
    assert business['root_icon']=='menuIconShop'
    logo=Image.open(io.BytesIO(base64.b64decode(business['logo_png'])));assert logo.size==(252,252) and logo.mode=='RGBA'
    assert logo.getchannel('A').getextrema()==(0,255)
    for scale,raw in enumerate(business['more_arrow'],1):assert Image.open(io.BytesIO(base64.b64decode(raw))).size==(8*scale,12*scale)
    assert all(row['title']and row['about']and '{'not in row['about']for row in business['features'])
    assert not set(business['preview_order'])&set(value['preview_order'])
    limits={row['id']:row for row in value['details']['double_limits']['rows']}
    assert (limits['channels']['left'],limits['channels']['right'])==(500,1000)
    assert (limits['dialogFilters']['left'],limits['dialogFilters']['right'])==(10,30)
    assert (limits['accounts']['left'],limits['accounts']['right'])==(3,6)
    assert value['layout']['bar_height']==28 and value['layout']['bar_ratio']==.5 and value['layout']['bar_text_skip']==11
    assert value['layout']['title_height']==48 and value['layout']['icon_title_padding']==[62,13,24,1]
    assert value['layout']['box_button_height']==34 and value['layout']['box_button_padding']==[6,10,10,10]
    assert value['layout']['box_margin']==[0,10,0,10]
    subscription=value['layout']['subscription']
    assert subscription['row_height']==39 and subscription['row_padding']==[9,2,17,3]
    assert subscription['button_height']==44 and subscription['button_padding']==[11,11,11,3]
    assert subscription['radio']==dict(diameter=22,thickness=2,outerSkip=10,skip=60)
    assert subscription['animation_duration']==120 and subscription['button_radius']==6
    assert subscription['subtitle_font']==11 and subscription['badge_font']==12
    assert value['labels']['lng_premium_subscribe_months_12']=='Annual'
    credits=value['layout']['credits']
    assert credits['button_width']==240 and credits['button_height']==40 and credits['button_text_top']==11
    assert credits['star_top']==39 and credits['title_font']==15 and credits['about_max_width']==236
    assert credits['action_padding']==[62,8,22,8] and credits['vertical_skip']==6
    assert set(credits['icons'])=={'gift','earn','stats','add'} and value['labels']['lng_credits_summary_title']=='Telegram Stars'
    assert set(value['layout']['settings_more'])=={'add','edit','logout'}
    assert all(value['labels'][key] for key in ('lng_menu_add_account','lng_settings_information','lng_settings_logout','lng_sure_logout','lng_cancel'))
    assert value['details']['stories']['footer'].startswith('* Available')
    for detail in value['details'].values():
        assert all(row['title'] and row['about']['one'] and row['about']['other'] for row in detail['rows'])
    masks=0
    for layers in value['masks'].values():
        for layer in layers:
            if 'svg' in layer:
                assert b'<svg' in base64.b64decode(layer['svg']);continue
            for scale,encoded in enumerate(layer['png'],1):
                image=Image.open(io.BytesIO(base64.b64decode(encoded))).convert('RGBA')
                side=20 if layer['source']=='settings/add' else 24
                assert image.size==(side*scale,side*scale),(layer['source'],image.size)
                pixels=image.get_flattened_data() if hasattr(image,'get_flattened_data') else image.getdata()
                coverage=[round((r*11+g*16+b*5)/32)*a//255 for r,g,b,a in pixels]
                assert min(coverage)==0 and max(coverage)>240,layer['source']
                masks+=1
    assert value['source_inputs'] and all(len(h)==64 for h in value['source_inputs'].values())
    for variants in value['dividers'].values():
        base=None
        for scale,encoded in enumerate(variants,1):
            image=Image.open(io.BytesIO(base64.b64decode(encoded)))
            if base is None:base=image.size
            assert image.size==(base[0]*scale,base[1]*scale)
    print('PASS Premium22 overview/19 carousel,11-7-9 native lists,',masks,'original masks, plurals, defaults and provenance; source-only')

if __name__=='__main__':main()
