"""Reproduce the pinned Windows read-only key legend and Settings help assets."""
from __future__ import annotations
import argparse,base64,hashlib,json,re,subprocess
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
COMMIT='bf4f714036f21c750d535dab199c811b3f9bfdd4'
LIB_UI='caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
TARGET=ROOT/'client/src/app_desktop/assets/application/keys_legend/catalog.json'

def encode(value):return (json.dumps(value,ensure_ascii=False,indent=2)+'\n').encode()

def closing(text,start):
    """Find an initializer's closing brace, respecting quoted C++ literals."""
    depth=0;quote=None;escaped=False
    for i in range(start,len(text)):
        ch=text[i]
        if quote:
            if escaped:escaped=False
            elif ch=='\\':escaped=True
            elif ch==quote:quote=None
        elif ch in ('"',"'"):quote=ch
        elif ch=='{':depth+=1
        elif ch=='}':
            depth-=1
            if depth==0:return i
    raise AssertionError('Unbalanced source initializer')

def generate(reference):
    git=['git','-C',str(reference)]
    assert subprocess.check_output(git+['rev-parse','HEAD'],text=True).strip()==COMMIT
    inputs={}
    tree=set(subprocess.check_output(git+['ls-tree','-r','--name-only',COMMIT,'Telegram/Resources/icons'],text=True).splitlines())
    def read(name):
        data=subprocess.check_output(git+['show',COMMIT+':'+name])
        assert (reference/name).read_bytes().replace(b'\r\n',b'\n')==data.replace(b'\r\n',b'\n'),name
        inputs[name]=hashlib.sha256(data).hexdigest();return data
    lang=read('Telegram/Resources/langs/lang.strings').decode('utf-8-sig')
    strings={k:json.loads('"'+v+'"')for k,v in re.findall(r'"([\w#]+)"\s*=\s*"((?:\\.|[^"\\])*)";',lang)}
    source=read('Telegram/SourceFiles/boxes/keys_legend.cpp').decode()
    controls=read('Telegram/SourceFiles/ui/controls/keys_legend.cpp').decode()
    style=read('Telegram/SourceFiles/boxes/keys_legend.style').decode()
    ui_layers=subprocess.check_output(['git','-C',str(reference/'Telegram/lib_ui'),'show',LIB_UI+':ui/layers/layers.style'])
    inputs['lib_ui:ui/layers/layers.style']=hashlib.sha256(ui_layers).hexdigest()
    commands=read('Telegram/SourceFiles/core/shortcuts.h').decode()
    read('Telegram/SourceFiles/core/shortcuts.cpp')
    main=read('Telegram/SourceFiles/settings/sections/settings_main.cpp').decode()
    icons=read('Telegram/SourceFiles/ui/menu_icons.style').decode()
    settings=read('Telegram/SourceFiles/settings/settings.style').decode()
    folders=re.findall(r'Command::(\w+)',commands.split('constexpr auto kShowFolder = {',1)[1].split('};',1)[0])
    functions={'CtrlKey':'Ctrl','ControlKey':'Ctrl','AltKey':'Alt','ShiftKey':'Shift','EscKey':'Esc',
        'SpaceKey':strings['lng_keys_legend_space'],'MiddleDragKey':strings['lng_photo_editor_keys_middle_drag'],
        'MiddleClickKey':strings['lng_photo_editor_keys_middle_click'],'DoubleClickKey':strings['lng_photo_editor_keys_double_click']}
    assert all(name+'()' in controls or name+'()' in source for name in functions)
    block=source.split('std::vector<Section> Sections(',1)[1].split('[[nodiscard]] St PanelSt()',1)[0]
    sections=[]
    for match in re.finditer(r'result\.push_back\(\{',block):
        start=match.end()-1;section=block[start:closing(block,start)+1]
        title=re.search(r'\.title\s*=\s*tr::(\w+)\(tr::now\)',section)
        at=re.search(r'\.rows\s*=\s*\{',section).end()-1;stop=closing(section,at);pos=at+1;rows=[]
        while pos<stop:
            if section[pos] not in ' \n\r\t,':
                assert section[pos]=='{',section[pos:pos+50]
                end=closing(section,pos);row=section[pos+1:end];pos=end+1
                labels=list(re.finditer(r'tr::(\w+)\(tr::now\)',row));assert labels,row
                label=labels[-1];expr=row[:label.start()].strip().rstrip(',').strip()
                result=dict(text=strings[label[1]],text_key=label[1])
                single=re.fullmatch(r'caps\(Command::(\w+)\)',expr)
                if single:result['command']=single[1]
                elif expr.startswith('GroupCaps('):
                    result['group']=folders if '::Shortcuts::kShowFolder' in expr else re.findall(r'Command::(\w+)',expr)
                    assert result['group'],expr
                else:
                    pattern=r'u"((?:\\.|[^"\\])*)"_q|tr::(\w+)\(tr::now\)|(\w+Key)\(\)'
                    caps=[]
                    for token in re.finditer(pattern,expr):
                        caps.append(json.loads('"'+token[1]+'"')if token[1] is not None else strings[token[2]]if token[2]else functions[token[3]])
                    assert not re.sub(pattern,'',expr).strip(' {},\n\r\t'),expr
                    assert caps,expr;result['caps']=caps
                rows.append(result)
            else:pos+=1
        sections.append(dict(title=strings[title[1]]if title else'',title_key=title[1]if title else'',
            stick_to_previous='.stickToPrevious = true' in section,rows=rows))
    assert len(sections)==8
    layout={k:int(v)for k,v in re.findall(r'keysLegend(\w+):\s*(\d+)px;',style)}
    for role in ('Header','Title','Cap'):
        layout[role+'Font']=int(re.search(r'keysLegend'+role+r'Style:.*?font:\s*font\((\d+)px',style,re.S)[1])
    layout['CloseButtonSize']=int(re.search(r'boxTitleHeight:\s*(\d+)px',ui_layers.decode())[1])
    labels={k:strings[k]for k in ['lng_keys_legend_space','lng_keys_legend_title','lng_settings_faq','lng_settings_faq_link','lng_settings_features',
        'lng_telegram_features_url','lng_settings_ask_question','lng_settings_ask_sure','lng_settings_ask_ok','lng_settings_faq_button']}
    assert all(k in main or k in controls or k in source for k in labels)
    masks={}
    for key,symbol in [('faq','menuIconFaq'),('features','menuIconEmojiObjects'),('ask','menuIconDiscussion'),('keyboard','settingsFaqKeysLegendIcon')]:
        definition=re.search(re.escape(symbol)+r':\s*icon\s*\{(.*?);',icons+'\n'+settings,re.S)
        assert definition,symbol
        names=re.findall(r'\{\s*"([^"]+)"',definition[1]);assert len(names)==1
        masks[key]=dict(symbol=symbol,source=names[0])
        if 'Telegram/Resources/icons/'+names[0]+'.png' in tree:
            images=[]
            for scale in (1,2,3):
                name='Telegram/Resources/icons/'+names[0]+(''if scale==1 else'@'+str(scale)+'x')+'.png'
                images.append(base64.b64encode(read(name)).decode())
            masks[key]['png']=images
        else:masks[key]['svg']=base64.b64encode(read('Telegram/Resources/icons/'+names[0]+'.svg')).decode()
    legend_button=re.search(r'settingsFaqKeysLegend:\s*IconButton\s*\{(.*?)\n\}',settings,re.S)[1]
    layout['HelpButtonWidth']=int(re.search(r'width:\s*(\d+)px',legend_button)[1])
    layout['HelpButtonHeight']=int(re.search(r'height:\s*(\d+)px',legend_button)[1])
    layout['HelpIconPosition']=[int(x)for x in re.search(r'iconPosition:\s*point\((\d+)px,\s*(\d+)px\)',legend_button).groups()]
    return encode(dict(upstream_commit=COMMIT,lib_ui_commit=LIB_UI,license='GPL-3.0-or-later',copyright='Telegram Desktop authors',
        source_inputs=inputs,platform='windows',sections=sections,layout=layout,labels=labels,masks=masks))

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--reference-root',type=Path,required=True);parser.add_argument('--verify-only',action='store_true');args=parser.parse_args()
    data=generate(args.reference_root)
    if args.verify_only:assert TARGET.read_bytes()==data,'source key legend catalog changed'
    else:TARGET.parent.mkdir(parents=True,exist_ok=True);TARGET.write_bytes(data)
    value=json.loads(data);print('Verified'if args.verify_only else'Imported',len(value['sections']),'source legend sections /',sum(len(s['rows'])for s in value['sections']),'rows /9PNG and1SVG original help icons')

if __name__=='__main__':main()
