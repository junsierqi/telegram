"""Check read-only legend content, original masks and pinned provenance."""
import argparse,base64,io,json
from pathlib import Path
from PIL import Image
if __package__:
    from .import_desktop_keys_legend import TARGET, generate
else:
    from import_desktop_keys_legend import TARGET, generate

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--reference-root',type=Path,required=True);args=parser.parse_args()
    data=TARGET.read_bytes();assert data==generate(args.reference_root)
    value=json.loads(data);sections=value['sections']
    assert len(sections)==8 and [len(s['rows'])for s in sections]==[1,6,13,17,3,3,7,4]
    assert [s['stick_to_previous']for s in sections]==[True,False,False,False,True,False,False,False]
    assert all(row['text'] and len(set(row)&{'command','group','caps'})==1 for s in sections for row in s['rows'])
    assert sections[0]['rows'][0]['caps']==['Shift','?']
    assert sections[2]['rows'][2]['group']==['ChatPinned'+str(n)for n in range(1,9)]
    assert sections[2]['rows'][5]['group']==['ShowAllChats',*['ShowFolder'+str(n)for n in range(1,7)],'ShowFolderLast']
    layout=value['layout']
    for key,expected in {'PanelPadding':24,'OuterMargin':32,'CompactWidth':520,'ColumnMin':320,'ColumnMax':440,
        'ColumnGap':32,'SectionSkip':18,'HeaderHeight':56,'CapHeight':20,'CapRadius':4,'CapMinWidth':22,
        'CapMaxWidth':120,'CapPadding':6,'CapSkip':4,'TextSkip':12,'TextWidth':360,'TextMinWidth':100,
        'HeaderFont':16,'TitleFont':12,'CapFont':12,'HelpButtonWidth':40,'HelpButtonHeight':40,'CloseButtonSize':48}.items():assert layout[key]==expected,key
    assert layout['HelpIconPosition']==[6,6]
    assert set(value['masks'])=={'faq','features','ask','keyboard'}
    for key,mask in value['masks'].items():
        if key=='keyboard':
            svg=base64.b64decode(mask['svg']);assert b'width="28" height="28"' in svg
        else:
            assert len(mask['png'])==3
            for scale,raw in enumerate(mask['png'],1):
                image=Image.open(io.BytesIO(base64.b64decode(raw)));assert image.size==(24*scale,24*scale)
                assert image.mode in ('RGB','RGBA','P','L','LA')
    assert len(value['source_inputs'])==20
    print('PASS source legend8sections/54rows/layout/9originalPNG+28pxSVG/help links/provenance; source-only')

if __name__=='__main__':main()
