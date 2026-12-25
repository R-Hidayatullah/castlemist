#!/usr/bin/env python3
"""Resolve recovered GW2 file IDs using CastleMist's documented MFT format.
Read-only archive access. Optional texture decode via your local gw2dat_cli.
"""
import argparse
import csv
import html
import json
from pathlib import Path
import struct
import subprocess


def resolve(dat, wanted):
    size = dat.stat().st_size
    result = {}
    with dat.open('rb') as f:
        def read_at(offset, length):
            if offset < 0 or length < 0 or offset + length > size:
                raise ValueError('Archive record outside file')
            f.seek(offset)
            data = f.read(length)
            if len(data) != length:
                raise ValueError('Truncated archive')
            return data
        header = read_at(0, 40)
        mft, mft_size = struct.unpack_from('<QI', header, 24)
        mh = read_at(mft, 24)
        count = struct.unpack_from('<I', mh, 12)[0]
        if count < 3 or count * 24 > mft_size or mft + count * 24 > size:
            raise ValueError('Invalid MFT entry count/size')
        # MFT_ENTRY_INDEX_NUM == 1, after the 24-byte MFT header.
        off, length = struct.unpack_from('<QI', read_at(mft + 48, 24))
        if off + length > size:
            raise ValueError('Invalid file ID index bounds')
        f.seek(off)
        left = length // 8
        while left:
            n = min(left, 65536)
            buf = f.read(n * 8)
            if len(buf) != n * 8:
                raise ValueError('Truncated file ID index')
            for fid, base in struct.iter_unpack('<II', buf):
                if fid in wanted and 1 <= base < count:
                    result.setdefault(fid, set()).add(base)
            left -= n
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dat', type=Path, required=True)
    ap.add_argument('--cli', type=Path, help='Optional local gw2dat_cli.exe')
    ap.add_argument('--out', type=Path, default=Path('hero_ui_export'))
    ap.add_argument('--priority-only', action='store_true')
    a = ap.parse_args()
    a.dat = a.dat.resolve(strict=True)
    if a.cli:
        a.cli = a.cli.resolve(strict=True)
    a.out = a.out.resolve()
    a.out.mkdir(parents=True, exist_ok=True)
    meta = json.loads(Path(__file__).with_name('hero_ui_assets.json').read_text(encoding='utf-8'))
    rows = [r.copy() for r in meta['assets'] if not a.priority_only or r['file_id'] in meta['priority_ids']]
    found = resolve(a.dat, {r['file_id'] for r in rows})
    for r in rows:
        fid = r['file_id']
        bases = sorted(found.get(fid, ()))
        r.update(base_ids=bases, base_id=bases[0] if len(bases) == 1 else None,
                 mft_index=bases[0]-1 if len(bases)==1 else None,
                 status='resolved' if len(bases)==1 else 'ambiguous' if bases else 'not_found', image='')
        if a.cli and len(bases)==1:
            png = a.out / f'{fid}.png'
            tmp = a.out / f'{fid}.tmp.png'
            tmp.unlink(missing_ok=True)
            try:
                proc = subprocess.run([str(a.cli), 'texture', '--dat', str(a.dat), '--index', str(bases[0]-1), '--out', str(tmp)], capture_output=True, text=True, errors='replace', timeout=180)
                if proc.returncode == 0 and tmp.is_file() and tmp.stat().st_size > 8 and tmp.open('rb').read(8) == b'\x89PNG\r\n\x1a\n':
                    tmp.replace(png)
                    r.update(status='decoded', image=png.name)
                else:
                    r.update(status='decode_failed', decoder_output=(proc.stderr+'\n'+proc.stdout)[-2000:])
            except (OSError, subprocess.TimeoutExpired) as exc:
                r.update(status='decode_failed', decoder_output=str(exc))
            finally:
                tmp.unlink(missing_ok=True)
        print(fid, bases, r['status'], flush=True)
    (a.out/'resolved.json').write_text(json.dumps({**meta,'assets':rows},indent=2)+'\n',encoding='utf-8')
    with (a.out/'resolved.csv').open('w',newline='',encoding='utf-8') as f:
        w=csv.DictWriter(f,fieldnames=['file_id','base_id','mft_index','base_ids','category','slot_enums','status','image','reference_va','note'],extrasaction='ignore')
        w.writeheader();w.writerows(rows)
    cards=[]
    for r in rows:
        label=f"File {r['file_id']} | Base {r['base_id'] if r['base_id'] is not None else 'unresolved'}"
        desc=f"{r['category']} | enum {r['slot_enums'] or '-'} | {r['status']}"
        art=f'<img src="{html.escape(r["image"],quote=True)}" loading="lazy" alt="">' if r['image'] else '<span class="placeholder">No image decoded</span>'
        cards.append(f'<button type="button" class="asset" data-label="{html.escape(label,quote=True)}" data-info="{html.escape(desc+" | "+r["note"],quote=True)}" data-image="{html.escape(r["image"],quote=True)}"><div class="art">{art}</div><strong>{html.escape(label)}</strong><small>{html.escape(desc)}</small></button>')
    page='''<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>GW2 equipment artwork inspector</title><style>
    *{box-sizing:border-box}body{font:15px system-ui;background:#161719;color:#eee;margin:24px}header{max-width:950px}p,small{color:#bbb}input{font:inherit;padding:10px;width:min(100%,450px);background:#232528;color:white;border:1px solid #666;border-radius:5px}main{display:grid;grid-template-columns:minmax(0,1fr) 270px;gap:20px;margin-top:20px}#grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:12px;align-content:start}.asset{text-align:left;color:#eee;background:#222427;border:1px solid #444;border-radius:6px;padding:10px;cursor:pointer}.asset[hidden]{display:none}.asset[aria-pressed=true]{outline:2px solid #d1ad73}.art{height:125px;display:grid;place-items:center;background:repeating-conic-gradient(#303236 0% 25%,#26282b 0% 50%) 0/20px 20px;margin-bottom:10px}.art img{max-width:100%;max-height:125px;object-fit:contain}.placeholder{font-size:12px;color:#aaa}strong,small{display:block;overflow-wrap:anywhere}small{font-size:11px;margin-top:5px}aside{position:sticky;top:20px;align-self:start;border:1px solid #444;border-radius:6px;padding:15px}aside img{max-width:100%;max-height:350px}#detail{overflow-wrap:anywhere}@media(max-width:680px){main{grid-template-columns:1fr}aside{position:static;grid-row:1}}
    </style><header><h1>Equipment artwork inspector</h1><p>Recovered file references. Select a card to inspect it. This is an asset browser, not the original Hero panel. Blank cards are unresolved or undecoded; names and visual roles are unverified.</p><input id="q" placeholder="Filter by file ID, base ID, enum or category" aria-label="Filter assets"></header><main><div id="grid">'''+''.join(cards)+'''</div><aside><h2 id="selected">Select artwork</h2><img id="big" hidden alt="Selected artwork"><p id="detail"></p></aside></main><script>
    const cards=[...document.querySelectorAll('.asset')]; const q=document.getElementById('q');q.addEventListener('input',()=>{for(const c of cards)c.hidden=!c.textContent.toLowerCase().includes(q.value.toLowerCase());});for(const c of cards){c.setAttribute('aria-pressed','false');c.addEventListener('click',()=>{for(const x of cards)x.setAttribute('aria-pressed',String(x===c));document.getElementById('selected').textContent=c.dataset.label;document.getElementById('detail').textContent=c.dataset.info;const img=document.getElementById('big');img.hidden=!c.dataset.image;if(c.dataset.image)img.src=c.dataset.image;else img.removeAttribute('src');});}
    </script></html>'''
    (a.out/'index.html').write_text(page,encoding='utf-8')
    print('Report:',a.out/'index.html')


if __name__=='__main__':
    main()
