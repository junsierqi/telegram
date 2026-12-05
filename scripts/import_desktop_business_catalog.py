"""Reproduce Business configuration artwork, text and source contracts."""
from pathlib import Path
import argparse,base64,gzip,json,os,re,subprocess,tempfile
from PIL import Image
if __package__:
    from . import import_desktop_business_hours as hours
else:
    import import_desktop_business_hours as hours

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

TARGET=hours.TARGET

def generate(reference,renderer=hours.RENDERER,renderer_repo=hours.RENDERER_REPO):
    payload=hours.generate(reference,renderer,renderer_repo)
    catalog=json.loads(payload['catalog.json']);inputs=catalog['inputs']
    def read(name):
        data=subprocess.check_output(['git','-C',str(reference),'show',hours.TD+':'+name])
        inputs[name]=hours.digest(data);return data
    sources='\n'.join(read('Telegram/SourceFiles/'+name).decode()for name in [
        'settings/business/settings_greeting.cpp','settings/business/settings_away_message.cpp','settings/business/settings_quick_replies.cpp','settings/business/settings_shortcut_messages.cpp','ui/chat/chat.style','chat_helpers/chat_helpers.style','data/business/data_shortcut_messages.cpp','data/data_premium_limits.cpp',
        'settings/business/settings_recipients_helper.cpp','settings/settings_common.cpp',
        'settings/business/settings_chat_links.cpp','settings/business/settings_location.cpp',
        'settings/business/settings_chat_intro.cpp',
        'settings/business/settings_chatbots.cpp','data/business/data_business_chatbots.cpp',
        'boxes/filters/edit_filter_chats_list.cpp','boxes/filters/edit_filter_chats_preview.cpp',
        'window/window.style','ui/vertical_list.cpp','ui/boxes/time_picker_box.cpp','ui/boxes/choose_date_time.cpp','lang/lang_keys.cpp'])
    ui=reference/'Telegram/lib_ui'
    basic=subprocess.check_output(['git','-C',str(ui),'show',catalog['lib_ui_commit']+':ui/basic.style'])
    assert hours.digest(basic)==inputs['lib_ui:ui/basic.style']
    text_font=int(re.search(rb'^fsize:\s*(\d+)px;',basic,re.M)[1])
    for name in ['ui/style/style_core_types.h','ui/widgets/labels.cpp','ui/widgets/tooltip.cpp','ui/layers/box_layer_widget.cpp','ui/widgets/fields/input_field.cpp','ui/widgets/buttons.cpp','ui/widgets/buttons.h','ui/layers/generic_box.cpp','ui/layers/generic_box.h']:
        inputs['lib_ui:'+name]=hours.digest(subprocess.check_output(['git','-C',str(ui),'show',catalog['lib_ui_commit']+':'+name]))
    for name in ['history/view/history_view_context_menu.cpp','boxes/delete_messages_box.cpp','ui/controls/send_button.cpp']:
        read('Telegram/SourceFiles/'+name)
    lang=read('Telegram/Resources/langs/lang.strings').decode('utf-8-sig')
    strings={k:json.loads('"'+v+'"')for k,v in re.findall(r'"([\w#]+)"\s*=\s*"((?:\\.|[^"\\])*)";',lang)}
    keys={'lng_chat_intro_default_title','lng_chat_intro_default_message','lng_context_copy_text','lng_context_edit_msg','lng_context_delete_msg','lng_context_select_msg','lng_context_clear_selection','lng_context_delete_selected','lng_selected_delete_sure','lng_edit_message','lng_selected_delete_sure_this','lng_business_edit_messages'}|set(re.findall(r'tr::(lng_\w+)',sources))|{'lng_days','lng_month_day','lng_month_day_year','lng_mediaview_date_time'}|{f'lng_month{i}_small'for i in range(1,13)}
    for key in sorted(keys):
        if key in strings:catalog['labels'][key]=strings[key]
        else:
            for suffix in ['#one','#other']:
                if key+suffix in strings:catalog['labels'][key+suffix]=strings[key+suffix]
    masks={}
    for key,name in [('new','folders/folder_new_chats'),('existing','folders/folder_existing_chats'),('contacts','folders/folders_type_contacts'),('noncontacts','folders/folders_type_noncontacts'),('add','settings/add'),('remove','settings/remove'),('close','simple_close'),('template-replies','chat/large_quickreply'),('template-away','chat/large_away'),('template-save','chat/input_save')]:
        values=[]
        for scale in [1,2,3]:
            suffix=(''if scale==1 else f'@{scale}x')+'.png'
            if key=='close':
                path='icons/'+name+suffix;data=subprocess.check_output(['git','-C',str(ui),'show',catalog['lib_ui_commit']+':'+path]);inputs['lib_ui:'+path]=hours.digest(data)
            else:data=read('Telegram/Resources/icons/'+name+suffix)
            values.append(base64.b64encode(data).decode())
        masks[key]=values
    catalog['masks']=masks;catalog['template_welcome_svg']=base64.b64encode(read('Telegram/Resources/icons/chat/large_welcome.svg')).decode();catalog['animations']={'hours':catalog['animation']}
    env=os.environ.copy();env['PATH']='C:/Qt/6.11.3/msvc2022_64/bin;'+str(renderer.parent)+';'+env.get('PATH','')
    for key,frames in [('greeting',180),('sleep',180),('writing',176),('phone',139),('chat_link',125),('chat_automation',180)]:
        source=f'Telegram/Resources/animations/{"settings/" if key=="chat_automation" else ""}{key}.tgs';tgs=read(source);raw=gzip.decompress(tgs);doc=json.loads(raw)
        start=60 if key=='chat_automation' else 0
        assert doc['fr']==60 and doc['w']==doc['h']==512 and doc.get('ip',0)==start and doc['op']-start==frames
        meta=dict(source=source,source_sha256=hours.digest(tgs),json_sha256=hours.digest(raw),frames=frames,fps=60,columns=20,atlases=[])
        if start:meta['source_frame_start']=start
        payload[key+'.tgs']=tgs
        with tempfile.TemporaryDirectory(prefix='business-'+key+'-')as temp:
            folder=Path(temp);(folder/(key+'.json')).write_bytes(raw)
            rendered=subprocess.run([str(renderer),str(folder/(key+'.json')),str(folder),key],env=env,capture_output=True,check=True,timeout=120)
            assert f'frames={frames} '.encode() in rendered.stdout,rendered.stdout
            for scale in [1,2,3]:
                name=f'{key}@{scale}x.png';data=(folder/name).read_bytes();image=Image.open(folder/name).convert('RGBA');assert image.size==(2000*scale,((frames+19)//20)*100*scale)
                payload[name]=data;meta['atlases'].append(dict(path=name,scale=scale,sha256=hours.digest(data),rgba_sha256=hours.digest(image.tobytes()),size=list(image.size)))
        catalog['animations'][key]=meta
    intro=read('Telegram/SourceFiles/settings/business/settings_chat_intro.cpp').decode()
    about=read('Telegram/SourceFiles/history/view/history_view_about_view.cpp').decode()
    read('Telegram/SourceFiles/data/business/data_business_common.h')
    intro_style=read('Telegram/SourceFiles/history/view/history_view_about_view.style').decode()
    assert 'intro_title_length_limit' in intro and 'intro_description_length_limit' in intro and 'data.customPhrases()' in about
    assert re.search(r'chatIntroWidth:\s*224px;',intro_style)
    catalog['chat_intro']=dict(title_limit_default=32,description_limit_default=70,input_allow_exceed='max(limit/2,9)',counter_threshold='min(limit/2,9), shown strictly below threshold',preview_width=224,sticker_size=96,title_margins=[11,16,11,4],description_margins=[11,0,11,0],sticker_padding=[10,8,10,16],input_margins=[20,15,20,8],custom_phrases='either title or description nonempty; defaults only when both empty',save='leave/destruction except application quitting; outside-click disabled',random='provider hello sticker preview; not stored as explicit selected sticker')
    catalog['schema']='desktop-business-config/v1'
    catalog['quick_replies']=dict(shortcut_limit_default=100,name_valid_utf16=32,name_input_max=48,name_counter_threshold=9,cover='writing',order='reverse metadata order; count>0 only',empty_shortcut_visible=False,emplace_existing='exact name reuses ID; lookupShortcutId separately case-insensitive',message_editor='shared text history/actions and rich drafts; selection/media/real server pending',message_limit_default=20,empty_width=264,empty_padding=[10,20,10,16],empty_icon=[80,60],empty_skip=16,empty_position='center x; (available height - bubble height) / 3')
    catalog['date_maximum']='local current date-time plus1year, truncatedseconds, minus1second (ChooseDateTimeBox default)'
    catalog['quick_replies']['text_font']=text_font
    catalog['recipient_title']=dict(position=[24,13],font=16,additional_font=13,additional_skip=9,counts_categories=False,limit_feedback='none: EditBusinessChats passes nullptr showLimitReached')
    catalog['configuration']=dict(period_days=[7,14,21,28],greeting_default_days=7,recipient_user_limit=100,recipient_category_order=['new','existing','contacts','noncontacts'],recipient_radio_margins=[22,5,22,9],recipient_radio_text=[18,2],recipient_preview_height=44,recipient_preview_photo=[13,5,34],recipient_preview_name=[59,14],recipient_preview_remove=[30,30,10],caption_min_width=200,caption_alignment='top-center',away_minimum_local='2013-08-01T00:00:00',away_default_seconds=86400)
    payload['catalog.json']=(json.dumps(catalog,ensure_ascii=False,indent=2)+'\n').encode()
    payload['NOTICE.md']=(f'# Business configuration artwork\n\nOriginal Telegram Desktop resources at {hours.TD}; GPL-3.0-or-later.\nOriginal hours/greeting/sleep TGS: all180frames each; writing: all176frames; phone: all139frames; chat_link: all125frames; settings/chat_automation: all180frames (source inpoint60, outpoint240). 100px at1x/2x/3x, without recoloring or cropping.\nRendered with desktop-app/rlottie {hours.RL}; shared renderer tools/desktop_assets/security/export.cpp and CMakeLists.txt.\nOriginal category/action masks, labels, style/caller inputs and atlas/RGBA hashes are recorded in catalog.json.\nSee https://github.com/telegramdesktop/tdesktop/blob/{hours.TD}/LEGAL.\n').encode()
    return payload

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--reference-root',type=Path,required=True);parser.add_argument('--renderer',type=Path,default=hours.RENDERER);parser.add_argument('--renderer-repo',type=Path,default=hours.RENDERER_REPO);parser.add_argument('--verify-only',action='store_true');args=parser.parse_args()
    payload=generate(args.reference_root,args.renderer,args.renderer_repo)
    if args.verify_only:
        assert {p.name for p in TARGET.iterdir()if p.is_file()}==set(payload)
        for name,data in payload.items():assert (desktop_asset_path(TARGET, name)).read_bytes()==data,name
    else:
        TARGET.mkdir(parents=True,exist_ok=True)
        for name,data in payload.items():
            path=desktop_asset_path(TARGET, name)
            if not path.exists()or path.read_bytes()!=data:path.write_bytes(data)
    print('PASS'if args.verify_only else'Imported','Business original labels/masks/styles/hours-greeting-sleep-writing-phone-chatlink-automation allframes/three scales;source-only')

if __name__=='__main__':main()
