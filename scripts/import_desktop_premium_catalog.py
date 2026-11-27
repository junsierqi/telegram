"""Reproduce the offline Premium catalog from the pinned desktop source.

The catalog contains original text and mask bytes, not subscription offers.
Account prices, demo documents and configured promotion order are server data.
"""
from __future__ import annotations
import argparse, base64, hashlib, json, re, subprocess
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
COMMIT='bf4f714036f21c750d535dab199c811b3f9bfdd4'
TARGET=ROOT/'client/src/app_desktop/assets/premium'

def digest(data): return hashlib.sha256(data).hexdigest()
def encode(value): return (json.dumps(value,ensure_ascii=False,indent=2)+'\n').encode('utf-8')

def generate(reference):
    inputs={}
    tree=set(subprocess.check_output(['git','-C',str(reference),'ls-tree','-r','--name-only',COMMIT,'Telegram/Resources/icons'],text=True).splitlines())
    def read(name):
        data=subprocess.check_output(['git','-C',str(reference),'show',COMMIT+':'+name])
        inputs[name]=digest(data)
        return data
    source=read('Telegram/SourceFiles/settings/sections/settings_premium.cpp').decode()
    styles='\n'.join(read(name).decode() for name in (
        'Telegram/SourceFiles/settings/settings.style',
        'Telegram/SourceFiles/settings/sections/settings_premium.style'))
    lang=read('Telegram/Resources/langs/lang.strings').decode('utf-8-sig')
    strings={key:json.loads('"'+value+'"') for key,value in re.findall(r'"(\w+)"\s*=\s*"((?:\\.|[^"\\])*)";',lang)}
    order_section=source.split('Order FallbackOrder()',1)[1].split('EntryMap()',1)[0]
    order=re.findall(r'u"([^"]+)"_q',re.sub(r'//[^\n]*','',order_section))
    entries={key:(icon,title,about,bool(badge)) for key,icon,title,about,badge in re.findall(
        r'u"([^"]+)"_q,\s*Entry\s*\{\s*&st::(\w+),\s*tr::(\w+)\(\),\s*tr::(\w+)\(\),\s*PremiumFeature::\w+,\s*(true,)?',source)}
    assert len(order)==22 and len(set(order))==22
    masks={}
    def icon_data(symbol):
        if symbol in masks: return symbol
        block=re.search(re.escape(symbol)+r':\s*icon\s*\{(.*?);',styles,re.S)
        assert block,symbol
        layers=[]
        for name,x,y in re.findall(r'\{\s*"([^"]+)"[^{}]*?(?:point\((\d+)px,\s*(\d+)px\))?\s*\}',block[1]):
            # Composite AiCompose is a24px transparent canvas with20px layers.
            if symbol=='settingsPremiumIconAiCompose': x=y='2'
            base=re.sub(r'-\d+x\d+$','',name)
            if 'Telegram/Resources/icons/'+base+'.png' not in tree:
                svg=read('Telegram/Resources/icons/'+base+'.svg')
                dimensions=re.search(r'-(\d+)x(\d+)$',name)
                side=int(dimensions[1]) if dimensions else 24
                layers.append(dict(source=base,offset=[int(x or 0),int(y or 0)],size=side,svg=base64.b64encode(svg).decode()))
                continue
            scale_bytes=[]
            for scale in (1,2,3):
                path='Telegram/Resources/icons/'+base+('' if scale==1 else '@'+str(scale)+'x')+'.png'
                scale_bytes.append(base64.b64encode(read(path)).decode())
            layers.append(dict(source=base,offset=[int(x or 0),int(y or 0)],png=scale_bytes))
        assert layers,symbol
        masks[symbol]=layers
        return symbol
    rows=[]
    for key in order:
        icon,title,about,new=entries[key]
        rows.append(dict(id=key,title=strings[title],about=strings[about],title_key=title,about_key=about,icon=icon_data(icon),new_badge=new))
    star=read('Telegram/Resources/icons/settings/star.svg')
    arrow=[]
    for scale in (1,2,3):
        path='Telegram/Resources/icons/settings/premium/arrow'+('' if scale==1 else '@'+str(scale)+'x')+'.png'
        arrow.append(base64.b64encode(read(path)).decode())
    labels={key:strings[key] for key in ('lng_premium_summary_title','lng_premium_summary_title_subscribed','lng_premium_summary_top_about')}
    return encode(dict(schema='native-premium-catalog/v1',tdesktop_commit=COMMIT,license='GPL-3.0-or-later; original Telegram Desktop resource notices apply',source_url='https://github.com/telegramdesktop/tdesktop/tree/'+COMMIT,source_inputs=inputs,labels=labels,features=rows,masks=masks,arrow=arrow,star_svg=base64.b64encode(star).decode()))

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root',type=Path,required=True)
    parser.add_argument('--verify-only',action='store_true')
    args=parser.parse_args()
    assert subprocess.check_output(['git','-C',str(args.reference_root),'rev-parse','HEAD'],text=True).strip()==COMMIT
    data=generate(args.reference_root);path=TARGET/'catalog.json'
    if args.verify_only:
        assert path.read_bytes()==data,'catalog differs from original source'
    else:
        path.parent.mkdir(exist_ok=True);path.write_bytes(data)
    print('Premium22 source features, original masks and provenance verified')

if __name__=='__main__': main()
