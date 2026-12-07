#!/usr/bin/env python3
"""Assert the native capture probe's actual widget geometry, in logical pixels."""
import json
from pathlib import Path
import sys
root = Path(sys.argv[1] if len(sys.argv) > 1 else 'build/rb7-redesign-pass1')
for width, height in [(1440,900),(1512,982)]:
    for mode in ['horiz','vert']:
        path = root / f'{mode}-{width}x{height}.json'
        data = json.loads(path.read_text())
        by_name = {w['name']:w for w in data}
        expected = {'Header':(0,32), 'Divider':(424,6) if mode=='horiz' else (362,6),
                    'LibraryArea':(430,height-430) if mode=='horiz' else (368,height-368)}
        expected.update({'Horizontal':(68,356), 'Decks':(204,220)} if mode=='horiz' else {'Vertical':(32,330)})
        for name,(y,h) in expected.items():
            actual=by_name[name]
            assert abs(actual['y']-y)<=2 and abs(actual['height']-h)<=2, (path.name,name,actual,(y,h))
        library=by_name['LibraryArea']['height'] / height
        assert library > (0.50 if mode=='horiz' else 0.55)
        assert by_name['Sidebar']['width']==208
        if mode=='horiz':
            assert by_name['Deck1']['width']==by_name['Deck2']['width']==width//2
        else:
            assert by_name['Spine']['width']==260
            assert by_name['SeratoDeck1']['width']==by_name['SeratoDeck2']['width']==(width-260)//2
        assert (root / (path.stem+'.png')).stat().st_size>100000
        print(f'{path.stem}: library {by_name["LibraryArea"]["height"]}px ({library:.3%}); sections {expected}')
for name, y, h in [('mixer-fx-hidden',394,588),('vert-fx-expanded',404,578)]:
    p=root/(name+'.json')
    data={w['name']:w for w in json.loads(p.read_text())}
    assert data['LibraryArea']['y']==y and data['LibraryArea']['height']==h, (name,data['LibraryArea'])
    if name.startswith('mixer'):
        assert data['Mixer']['width']==176 and data['Mixer']['height']==220
        assert data['Deck1']['width']==data['Deck2']['width']==668
if len(sys.argv)>2:
    log=Path(sys.argv[2]).read_text()
    import re
    created=re.findall(r'Creating skin control object: "([^\"]+)"',log)
    assert created and all(k.startswith(('[Skin],','[App],')) for k in created), created
    for marker in ['Missing ControlKey','No such control','Error parsing','SKIN WARNING','Invalid ConfigKey']:
        assert marker.lower() not in log.lower(), marker
print('PASS')
