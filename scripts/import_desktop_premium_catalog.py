"""Reproduce the offline Premium catalog from the pinned desktop source.

The catalog contains original text and mask bytes, not subscription offers.
Account prices, demo documents and configured promotion order are server data.
"""
from __future__ import annotations
import argparse, base64, hashlib, json, re, subprocess
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
COMMIT='bf4f714036f21c750d535dab199c811b3f9bfdd4'
LIB_UI='caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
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
    strings={key:json.loads('"'+value+'"') for key,value in re.findall(r'"([\w#]+)"\s*=\s*"((?:\\.|[^"\\])*)";',lang)}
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
    labels={key:strings[key] for key in ('lng_premium_summary_title','lng_premium_summary_title_subscribed','lng_premium_summary_top_about','lng_premium_free','lng_premium')}
    preview_source=read('Telegram/SourceFiles/boxes/premium_preview_box.cpp').decode()
    limit_source=read('Telegram/SourceFiles/data/data_premium_limits.cpp').decode()
    business_source=read('Telegram/SourceFiles/settings/sections/settings_business.cpp').decode()
    domain_source=read('Telegram/SourceFiles/main/main_domain.h').decode()
    graphics=read('Telegram/SourceFiles/ui/effects/premium_graphics.cpp').decode()
    graphics_header=read('Telegram/SourceFiles/ui/effects/premium_graphics.h').decode()
    premium_style=read('Telegram/SourceFiles/ui/effects/premium.style').decode()
    boxes_style=read('Telegram/SourceFiles/boxes/boxes.style').decode()
    ui_root=reference/'Telegram/lib_ui'
    def read_ui_bytes(name):
        data=subprocess.check_output(['git','-C',str(ui_root),'show',LIB_UI+':'+name]);inputs['lib_ui:'+name]=digest(data);return data
    def read_ui(name):return read_ui_bytes(name).decode()
    ui_basic=read_ui('ui/basic.style');ui_layers=read_ui('ui/layers/layers.style');ui_widgets=read_ui('ui/widgets/widgets.style')
    def phrase(key):
        if key in strings: return dict(one=strings[key],other=strings[key])
        return dict(one=strings[key+'#one'],other=strings[key+'#other'])
    defaults={method:(key,int(number)) for method,key,number in re.findall(
        r'int PremiumLimits::(\w+)\(\) const\s*\{\s*return appConfigLimit\("([^"]+)",\s*(\d+)\);',limit_source)}
    account_default=int(re.search(r'kMaxAccounts\s*=\s*(\d+)',domain_source)[1]);account_premium=int(re.search(r'kPremiumMaxAccounts\s*=\s*(\d+)',domain_source)[1])
    limit_block=preview_source.split('void DoubledLimitsPreviewBox(',1)[1].split('void UpgradedStoriesPreviewBox(',1)[0]
    limit_rows=[]
    for match in re.finditer(r'entries.push_back\(\{(.*?)\}\);',limit_block,re.S):
        block=match[1];keys=re.findall(r'tr::(\w+)\(',block);assert len(keys)==2
        if 'Main::Domain::kMaxAccounts' in block:
            row=dict(id='accounts',left=account_default,right=account_premium,account_limit=True)
        else:
            method=re.search(r'limits\.(\w+Default)\(\)',block)[1];left=defaults[method];right=defaults[method.replace('Default','Premium')]
            row=dict(id=method.removesuffix('Default'),left_key=left[0],right_key=right[0],left=left[1],right=right[1])
        row.update(title=strings[keys[0]],about=phrase(keys[1]),title_key=keys[0],about_key=keys[1]);limit_rows.append(row)
    assert len(limit_rows)==11
    stories_block=preview_source.split('void UpgradedStoriesPreviewBox(',1)[1].split('void TelegramBusinessPreviewBox(',1)[0]
    story_rows=[]
    for title,about,icon in re.findall(r'\.title = tr::(\w+)\(\),\s*\.about = tr::(\w+)\(WithEntities\),\s*\.icon = &st::(\w+)',stories_block):
        story_rows.append(dict(id=title.removeprefix('lng_premium_stories_subtitle_'),title=strings[title],about=phrase(about),icon=icon_data(icon),title_key=title,about_key=about))
    assert len(story_rows)==7
    business_order=re.findall(r'u"([^"]+)"_q',business_source.split('Order FallbackOrder()',1)[1].split('EntryMap()',1)[0])
    business_types=dict(re.findall(r'if \(s == u"([^"]+)"_q\)\s*\{\s*return PremiumFeature::(\w+)',business_source))
    business_block=preview_source.split('void TelegramBusinessPreviewBox(',1)[1].split('object_ptr<Ui::GradientButton>',1)[0]
    business_entries={kind:(title,about,icon) for kind,title,about,icon in re.findall(r'case PremiumFeature::(\w+): push\(\s*tr::(\w+),\s*tr::(\w+),\s*st::(\w+)\);',business_block)}
    business_rows=[]
    for key in business_order:
        title,about,icon=business_entries[business_types[key]]
        business_rows.append(dict(id=key,title=strings[title],about=phrase(about),icon=icon_data(icon),title_key=title,about_key=about))
    assert len(business_rows)==9
    generic_block=source.split('std::vector<PremiumFeature> PremiumFeaturesOrder(',1)[1].split('std::unique_ptr<Ui::RpWidget>',1)[0]
    generic_keys=set(re.findall(r'if \(s == u"([^"]+)"_q\)',generic_block));preview_order=[key for key in order if key in generic_keys];assert len(preview_order)==19
    def scalar(name,text):return int(re.search(re.escape(name)+r':\s*(\d+)px',text)[1])
    def padding(name,text=styles):
        match=re.search(re.escape(name)+r':\s*margins\(([^)]+)\)',text);return [int(number) for number in re.findall(r'\d+',match[1])]
    request_button=boxes_style.split('requestsAcceptButton:',1)[1].split('}',1)[0]
    layout=dict(font_size=scalar('fsize',ui_basic),title_height=scalar('boxTitleHeight',ui_layers),box_width=scalar('boxWideWidth',ui_layers),bar_height=scalar('height',request_button),bar_radius=scalar('premiumLineRadius',premium_style),bar_text_skip=scalar('premiumLineTextSkip',premium_style),bar_ratio=float(re.search(r'kLimitRowRatio\s*=\s*([\d.]+)',graphics_header)[1]),title_padding=padding('settingsPremiumPreviewTitlePadding'),about_padding=padding('settingsPremiumPreviewAboutPadding'),line_padding=padding('settingsPremiumPreviewLinePadding'),icon_title_padding=padding('settingsPremiumPreviewIconTitlePadding'),icon_about_padding=padding('settingsPremiumPreviewIconAboutPadding'),icon_position=[int(n)for n in re.findall(r'\d+',re.search(r'settingsPremiumPreviewIconPosition:\s*point\(([^)]+)\)',styles)[1])],divider_label_padding=[int(n)for n in re.findall(r'\d+',re.search(r'defaultBoxDividerLabelPadding:\s*margins\(([^)]+)\)',ui_widgets)[1])])
    assert layout['bar_height']==28 and layout['box_width']==364 and layout['font_size']==13
    default_box=ui_layers.split('defaultBox: Box {',1)[1].split('}',1)[0]
    layout.update(box_button_height=scalar('buttonHeight',default_box),box_button_padding=padding('buttonPadding',default_box),box_margin=padding('margin',default_box))
    subscription_style=premium_style.split('premiumSubscriptionOption: PremiumOption {',1)[1].split('}',1)[0]
    radio_style=ui_widgets.split('defaultRadio: Radio {',1)[1].split('}',1)[0]
    preview_box=premium_style.split('premiumPreviewBox: Box(defaultBox) {',1)[1].split('premiumPreviewDoubledLimitsBox:',1)[0]
    offer_layout={key:scalar(name,subscription_style) for key,name in [('row_height','rowHeight'),('text_left','textLeft'),('subtitle_top','subtitleTop'),('badge_height','badgeHeight'),('badge_radius','badgeRadius')]}
    offer_layout.update(row_padding=padding('rowPadding',subscription_style),row_margins=padding('rowMargins',subscription_style),badge_margins=padding('badgeMargins',subscription_style),badge_shift=[int(n)for n in re.findall(r'\d+',re.search(r'badgeShift:\s*point\(([^)]+)\)',subscription_style)[1])],options_padding=padding('settingsPremiumOptionsPadding'),button_padding=padding('settingsPremiumButtonPadding'),button_height=scalar('buttonHeight',preview_box),button_text_top=scalar('textTop',preview_box),button_radius=scalar('roundRadiusLarge',ui_basic),animation_duration=int(re.search(r'universalDuration:\s*(\d+)',ui_basic)[1]),radio={key:scalar(key,radio_style)for key in ('diameter','thickness','outerSkip','skip')})
    layout['subscription']=offer_layout
    offer_layout['divider_height']=scalar('boxDividerHeight',ui_widgets)
    share_style=boxes_style.split('shareBoxListItem: PeerListItem(defaultPeerListItem) {',1)[1].split('nameFg:',1)[0]
    window_style=read('Telegram/SourceFiles/window/window.style').decode()
    badge_style=window_style.split('windowFiltersButton: SideBarButton(defaultSideBarButton) {',1)[1].split('badgeStyle:',1)[1]
    offer_layout['subtitle_font']=int(re.search(r'font\((\d+)px',share_style)[1])
    offer_layout['badge_font']=int(re.search(r'font\((\d+)px',badge_style)[1])
    for key in ('lng_premium_subscribe_months_1','lng_premium_subscribe_months_6','lng_premium_subscribe_months_12','lng_premium_subscribe_months_24','lng_premium_subscribe_total','lng_premium_subscribe_button','lng_premium_gift_per','lng_months#one','lng_months#other'):
        labels[key]=strings[key]
    read('Telegram/SourceFiles/ui/widgets/gradient_round_button.cpp')
    credits_source=read('Telegram/SourceFiles/settings/sections/settings_credits.cpp').decode()
    credits_style=read('Telegram/SourceFiles/ui/effects/credits.style').decode()
    read('Telegram/SourceFiles/ui/effects/premium_top_bar.cpp')
    read('Telegram/SourceFiles/ui/effects/credits_graphics.cpp')
    read('Telegram/SourceFiles/settings/settings_credits_graphics.cpp')
    read('Telegram/SourceFiles/lang/lang_tag.cpp')
    read('Telegram/SourceFiles/boxes/gift_credits_box.cpp')
    credits_button=credits_style.split('creditsSettingsBigBalanceButton:',1)[1].split('}',1)[0]
    credits_cover=credits_style.split('creditsPremiumCover:',1)[1].split('creditsCurrencyCoverLottieSize:',1)[0]
    credit_keys=('lng_credits_summary_title','lng_credits_summary_about','lng_credits_summary_balance','lng_credits_balance_me_count','lng_credits_topup_button','lng_credits_stats_button','lng_credits_gift_button','lng_credits_earn_button')
    labels.update({key:strings[key]for key in credit_keys})
    styles+='\n'+read('Telegram/SourceFiles/ui/menu_icons.style').decode()
    credits=dict(button_width=scalar('width',credits_button),button_height=scalar('height',credits_button),button_text_top=scalar('textTop',credits_button),star_top=scalar('starTopSkip',credits_cover),title_font=int(re.search(r'titleFont:\s*font\((\d+)px',credits_cover)[1]),about_max_width=scalar('aboutMaxWidth',credits_cover),row_padding=padding('boxRowPadding',ui_layers),action_padding=padding('padding',styles.split('settingsCreditsButton:',1)[1].split('}',1)[0]),divider_height=scalar('boxDividerHeight',ui_widgets),vertical_skip=scalar('defaultVerticalListSkip',ui_basic),icons={key:icon_data(symbol)for key,symbol in [('gift','settingsButtonIconGift'),('earn','settingsButtonIconEarn'),('stats','menuIconStats')]})
    credits['icons']['add']=icon_data('settingsIconAdd')
    layout['credits']=credits
    read('Telegram/SourceFiles/settings/sections/settings_main.cpp')
    read('Telegram/SourceFiles/window/window_controller.cpp')
    for key in ('lng_menu_add_account','lng_settings_information','lng_settings_logout','lng_sure_logout','lng_cancel'):
        labels[key]=strings[key]
    layout['settings_more']={key:icon_data(symbol)for key,symbol in [('add','menuIconAddAccount'),('edit','menuIconEdit'),('logout','menuIconLeaveAttention')]}
    business_map={key:(icon,title,about,bool(badge))for key,icon,title,about,badge in re.findall(
        r'u"([^"]+)"_q,\s*Entry\s*\{\s*&st::(\w+),\s*tr::(\w+)\(\),\s*tr::(\w+)\(\),\s*PremiumFeature::\w+,\s*(true,)?',business_source)}
    assert len(business_map)==9 and set(business_map)==set(business_order)
    business_features=[]
    for key in business_order:
        icon,title,about,new=business_map[key]
        business_features.append(dict(id=key,icon=icon_data(icon),title=strings[title],about=strings[about],title_key=title,about_key=about,new_badge=new))
    business_keys=('lng_business_title','lng_business_about','lng_business_unlocked','lng_business_subtitle_sponsored',
        'lng_business_button_sponsored','lng_business_about_sponsored','lng_business_about_sponsored_link',
        'lng_business_about_sponsored_url','lng_contacts_loading')
    labels.update({key:strings[key]for key in business_keys})
    business=dict(features=business_features,preview_order=business_order,root_icon=icon_data('menuIconShop'),
        logo_png=base64.b64encode(read('Telegram/Resources/art/business_logo.png')).decode(),
        top_skip=scalar('settingsFromFileTop',styles),cover_height=scalar('settingsPremiumTopHeight',styles),always_available=['business_bots'])
    business['more_arrow']=[base64.b64encode(read('Telegram/Resources/icons/dialogs/dialogs_topic_arrow'+(''if scale==1 else'@'+str(scale)+'x')+'.png')).decode()for scale in (1,2,3)]
    read('Telegram/SourceFiles/ui/chat/chat.style')
    read('Telegram/SourceFiles/ui/effects/premium_top_bar.cpp')
    read('Telegram/SourceFiles/ui/effects/premium.style')
    details=dict(double_limits=dict(title=strings['lng_premium_summary_subtitle_double_limits'],rows=limit_rows),stories=dict(title=strings['lng_premium_summary_subtitle_stories'],rows=story_rows,footer=strings['lng_premium_stories_about_mobile']),business=dict(title=strings['lng_business_title'],rows=business_rows))
    read('Telegram/SourceFiles/ui/vertical_list.cpp');read_ui('ui/widgets/box_content_divider.cpp');read_ui('ui/widgets/labels.cpp')
    dividers={kind:[base64.b64encode(read_ui_bytes('icons/box_divider_'+kind+('' if scale==1 else '@'+str(scale)+'x')+'.png')).decode()for scale in (1,2,3)]for kind in ('top','bottom')}
    return encode(dict(schema='native-premium-catalog/v1',tdesktop_commit=COMMIT,lib_ui_commit=LIB_UI,license='GPL-3.0-or-later; original Telegram Desktop resource notices apply',source_url='https://github.com/telegramdesktop/tdesktop/tree/'+COMMIT,source_inputs=inputs,labels=labels,features=rows,preview_order=preview_order,details=details,business=business,layout=layout,domain=dict(accounts_default=account_default,accounts_premium=account_premium),masks=masks,arrow=arrow,dividers=dividers,star_svg=base64.b64encode(star).decode()))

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
    print('Premium22 overview/19 carousel and11-7-9 native details; original masks and provenance verified')

if __name__=='__main__': main()
