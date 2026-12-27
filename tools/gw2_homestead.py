#!/usr/bin/env python3
"""Inspect, edit, and round-trip GW2 homestead layout v1 XML, offline."""
from __future__ import annotations

import argparse
import base64
import binascii
from collections import Counter
from decimal import Decimal, InvalidOperation, ROUND_HALF_UP
import json
import math
from pathlib import Path
import re
import sqlite3
import struct
import sys
import xml.etree.ElementTree as ET

MAX_BYTES = 16 * 1024 * 1024
UINT = re.compile(r"[0-9]+\Z")
DECORATION_TYPE = 30
DECORATION_ENDPOINT = 'homestead/decorations'

# Do not filter on MODL in the query: intermediary assets are useful evidence.
# File IDs and base IDs are different namespaces; always join through file_ids.
API_REFERENCE_SQL = """
SELECT a.data_id, a.file_id, f.base_id, e.container, a.role,
       EXISTS(SELECT 1 FROM chunks c WHERE c.base_id=e.base_id AND c.fourcc='GEOM')
FROM api_assets a LEFT JOIN file_ids f USING(file_id)
LEFT JOIN entries e USING(base_id)
WHERE a.type=30 OR a.type='homestead/decorations'
"""
NAMES_REFERENCE_SQL = """
SELECT r.data_id, r.file_id, f.base_id, e.container, r.pack_base, r.uid, r.text_id, l.name,
       r.base_id,
       EXISTS(SELECT 1 FROM main.chunks c WHERE c.base_id=e.base_id AND c.fourcc='GEOM')
FROM recovered.refs r LEFT JOIN recovered.localized l USING(text_id)
LEFT JOIN main.file_ids f ON f.file_id=r.file_id
LEFT JOIN main.entries e ON e.base_id=f.base_id
WHERE r.type=30
"""


def read_text(path):
    with Path(path).open('rb') as f:
        data = f.read(MAX_BYTES + 1)
    if len(data) > MAX_BYTES:
        raise ValueError('Input exceeds 16 MiB safety limit')
    return data.decode('utf-8-sig')


def parse_xml(text):
    if re.search(r'<!\s*(?:DOCTYPE|ENTITY)\b', text, re.I):
        raise ValueError('DTD/entity declarations are not supported')
    return ET.fromstring(text)


def uint(value, field):
    if isinstance(value, bool) or not UINT.fullmatch(str(value)):
        raise ValueError(f'{field}: expected an unsigned integer')
    n = int(value)
    if n > 0xffffffff:
        raise ValueError(f'{field}: exceeds uint32')
    return n


def decimal(value, field):
    if isinstance(value, bool) or not isinstance(value, (str, int, float, Decimal)):
        raise ValueError(f'{field}: expected finite numeric value')
    try:
        n = Decimal(str(value))
    except InvalidOperation as exc:
        raise ValueError(f'{field}: invalid numeric value') from exc
    if not n.is_finite() or abs(n) > Decimal('3.4028234e38'):
        raise ValueError(f'{field}: outside finite float32 range')
    return n


def number_text(value, field):
    n = decimal(value, field)
    # Preserve existing native decimal strings; new numeric JSON values use
    # the native writer's six-decimal presentation.
    return value if isinstance(value, str) and re.fullmatch(r'[+-]?\d+(?:\.\d+)?', value) else f'{n:.6f}'


def vector(value, field):
    v = value.split() if isinstance(value, str) else value
    if not isinstance(v, (list, tuple)) or len(v) != 3:
        raise ValueError(f'{field}: expected exactly three components')
    return [number_text(x, field) for x in v]


def decode(root):
    if root.tag != 'Decorations' or root.get('version') != '1':
        raise ValueError('Expected Decorations version="1"')
    uint(root.get('mapId', '0'), 'mapId')
    uint(root.get('type', '0'), 'type')
    if root.text and root.text.strip():
        raise ValueError('Unexpected non-whitespace text in Decorations')
    result = {'attributes': dict(root.attrib), 'props': []}
    for idx, elem in enumerate(root):
        if elem.tag != 'prop':
            raise ValueError(f'Unexpected root child {elem.tag!r}; refusing to lose data')
        if (elem.text and elem.text.strip()) or (elem.tail and elem.tail.strip()):
            raise ValueError(f'prop {idx}: unexpected free text')
        a = elem.attrib
        p = {'id': uint(a.get('id'), 'prop.id')}
        if 'name' in a:
            p['name'] = a['name']
        p['pos'] = vector(a.get('pos'), 'pos')
        p['rot'] = vector(a.get('rot'), 'rot')
        if 'scl' in a:
            p['scl'] = number_text(a['scl'], 'scl')
        extra = {k: v for k, v in a.items() if k not in ('id', 'name', 'pos', 'rot', 'scl')}
        if extra:
            p['extraAttributes'] = extra
        if len(elem):
            # Do not interpret payload bytes or attributes until their native
            # meanings are verified. Preserve nested element data instead.
            p['childrenXml'] = []
            for ch in elem:
                if ch.tail and ch.tail.strip():
                    raise ValueError(f'prop {idx}: unexpected text following nested element')
                ch.tail = None  # formatting between elements is not payload data
                p['childrenXml'].append(ET.tostring(ch, encoding='unicode'))
        result['props'].append(p)
    return result


def attributes(obj, field):
    if not isinstance(obj, dict) or not all(isinstance(k, str) and isinstance(v, str) for k, v in obj.items()):
        raise ValueError(f'{field}: expected string-to-string object')
    # ElementTree does not validate attribute-name syntax when serializing.
    if any(not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_.-]*', k) for k in obj):
        raise ValueError(f'{field}: unsupported attribute name')
    return obj


def encode(layout):
    if not isinstance(layout, dict) or set(layout) != {'attributes', 'props'}:
        raise ValueError('Expected JSON attributes and props fields')
    a = attributes(layout['attributes'], 'attributes')
    if a.get('version') != '1':
        raise ValueError('Expected version 1')
    uint(a.get('mapId', '0'), 'mapId')
    uint(a.get('type', '0'), 'type')
    root = ET.Element('Decorations', a)
    if not isinstance(layout['props'], list):
        raise ValueError('props must be an array')
    for p in layout['props']:
        if not isinstance(p, dict) or set(p) - {'id','name','pos','rot','scl','extraAttributes','childrenXml'}:
            raise ValueError('Unknown or malformed prop JSON field')
        a = {'id': str(uint(p.get('id'), 'prop.id'))}
        if 'name' in p:
            if not isinstance(p['name'], str):
                raise ValueError('name must be text')
            a['name'] = p['name']
        for k in ('pos', 'rot'):
            a[k] = ' '.join(vector(p.get(k), k))
        if 'scl' in p:
            a['scl'] = number_text(p['scl'], 'scl')
        extra = attributes(p.get('extraAttributes', {}), 'extraAttributes')
        if set(extra) & {'id','name','pos','rot','scl'}:
            raise ValueError('extraAttributes overlaps standard fields')
        a.update(extra)
        node = ET.SubElement(root, 'prop', a)
        children = p.get('childrenXml', [])
        if not isinstance(children, list) or not all(isinstance(c, str) for c in children):
            raise ValueError('childrenXml must be an array of XML strings')
        for child in children:
            node.append(parse_xml(child))
    # Indent only outer records, not inside opaque payload elements.
    root.text = '\n    ' if len(root) else None
    for i, prop in enumerate(root):
        prop.tail = '\n    ' if i+1 < len(root) else '\n'
    text = '<?xml version="1.0" encoding="UTF-8"?>\n' + ET.tostring(root, encoding='unicode', short_empty_elements=True) + '\n'
    parse_xml(text)  # reject illegal XML characters before writing
    return text


def load(path):
    return decode(parse_xml(read_text(path)))


def dump_json(obj):
    return json.dumps(obj, indent=2, ensure_ascii=False, allow_nan=False) + '\n'


def save(path, text, source=None, force=False):
    path = Path(path)
    if source is not None and path.resolve() == Path(source).resolve():
        raise ValueError('Choose a separate output path; refusing to overwrite input')
    with path.open('w' if force else 'x', encoding='utf-8', newline='\n') as f:
        f.write(text)


def counts(layout):
    return Counter(p['id'] for p in layout['props'])


def summary(layout):
    ps = layout['props']
    n = counts(layout)
    names = {}
    for p in ps:
        names.setdefault(p['id'], set()).add(p.get('name', ''))
    top = [{'id': i, 'names': sorted(names[i]), 'count': c} for i,c in n.most_common()]
    pos = [[float(v) for v in p['pos']] for p in ps]
    rot = [[float(v) for v in p['rot']] for p in ps]
    scales = [float(p.get('scl','1')) for p in ps]
    # Allow float32 conversion and six-decimal rounding of the XML writer. These grids describe the
    # observed exports, not a documented constraint of the import validator.
    def offgrid(values, steps, origins):
        return sum(abs(v - (o+round((v-o)/s)*s)) > 0.000001 for v,s,o in zip(values,steps,origins))
    return {'attributes': layout['attributes'], 'placements': len(ps),
            'uniqueDecorationIds': len(n), 'propsWithNestedXml': sum(bool(p.get('childrenXml')) for p in ps),
            'payloadTypes': dict(Counter((e.get('pt', '?')+' / v'+e.get('v','?'))
                for p in ps for x in p.get('childrenXml',[]) for e in [parse_xml(x)] if e.tag=='payload')),
            'positionMin': [min(v) for v in zip(*pos)] if ps else None,
            'positionMax': [max(v) for v in zip(*pos)] if ps else None,
            'scaleMin': min(scales, default=None), 'scaleMax': max(scales, default=None),
            'offObservedPositionGridComponents': sum(offgrid(v,[1/256]*3,[0]*3) for v in pos),
            'offObservedRotationGridComponents': sum(offgrid(v,[math.tau/256,math.tau/256,math.tau/1024],[0]*3) for v in rot),
            'offObservedScaleGrid': sum(offgrid([v],[11/252],[54/252]) or not (54/252-0.0000006 <= v <= 747/252+0.0000006) for v in scales),
            'decorationCounts': top}


def inspect_payloads(layout):
    """Expose observed payload fields without assigning unverified semantics."""
    rows = []
    for i, p in enumerate(layout['props']):
        for child in p.get('childrenXml', []):
            e = parse_xml(child)
            row = {'propIndex': i, 'id': p['id'], 'name': p.get('name', ''),
                   'element': e.tag, 'attributes': dict(e.attrib), 'xml': child}
            if e.tag == 'payload' and e.get('v') == '1' and len(e) == 0:
                if e.get('pt') == '1':
                    row['text'] = e.text or ''
                elif e.get('pt') == '2':
                    parts = (e.text or '').split(';')
                    if len(parts) == 4:
                        try:
                            blocks = [base64.b64decode(x, validate=True) for x in parts[:3]]
                            row['blockSizes'] = list(map(len, blocks))
                            row['blockHex'] = [b.hex(' ') for b in blocks]
                            row['animationToken'] = parts[3]
                            if list(map(len, blocks)) == [45, 28, 56]:
                                row['appearanceBytes'] = list(blocks[0])
                                row['candidateSkinIds'] = list(struct.unpack('<7I', blocks[1]))
                                dyes = struct.unpack('<28H', blocks[2])
                                row['candidateDyeGroups'] = [list(dyes[j:j+4]) for j in range(0,28,4)]
                        except (ValueError, binascii.Error):
                            row['note'] = 'Unrecognized binary encoding; original XML retained.'
            rows.append(row)
    return {'payloadCount': len(rows), 'note': 'Skin/dye field interpretation and slot order are not client-verified; raw bytes are authoritative.', 'payloads': rows}


def translate(layout, delta, snap=False):
    d = [decimal(v, 'delta') for v in delta]
    for p in layout['props']:
        if p.get('childrenXml'):
            raise ValueError('Layout contains opaque decoration payloads; cannot guarantee safe translation')
    for p in layout['props']:
        v = [decimal(x, 'pos')+dx for x,dx in zip(p['pos'],d)]
        if snap:
            v = [(x*256).to_integral_value(rounding=ROUND_HALF_UP)/256 for x in v]
        p['pos'] = [f'{decimal(x,"pos"):.6f}' for x in v]
    return layout


def readonly_uri(path):
    path = Path(path)
    if not path.is_file():
        raise ValueError(f'Database not found: {path}')
    return path.resolve().as_uri()+'?mode=ro'


def resolve(layout, dbpath, namespath=None):
    con = sqlite3.connect(readonly_uri(dbpath), uri=True)
    try:
        con.execute('PRAGMA query_only=ON')
        tables = {r[0] for r in con.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        required = {'file_ids', 'entries', 'chunks'}
        if not required <= tables:
            raise ValueError(f'Index is missing tables: {sorted(required-tables)}')
        n = counts(layout)
        names = {p['id']:p['name'] for p in layout['props'] if p.get('name')}
        references = {i: [] for i in n}
        diagnostics = {'apiAssetsAvailable': 'api_assets' in tables,
                       'namesCatalogUsed': False,
                       'apiNumericDecorationRows': None, 'apiTextDecorationRows': None,
                       'apiDecorationObjects': None, 'warnings': []}
        if 'api_objects' in tables:
            diagnostics['apiDecorationObjects'] = dict(con.execute(
                "SELECT typeof(type),count(*) FROM api_objects WHERE type=30 OR type='homestead/decorations' GROUP BY typeof(type)"))
        if 'api_assets' in tables:
            counts_by_type = dict(con.execute(
                "SELECT typeof(type),count(*) FROM api_assets WHERE type=30 OR type='homestead/decorations' GROUP BY typeof(type)"))
            diagnostics['apiNumericDecorationRows'] = counts_by_type.get('integer',0)
            diagnostics['apiTextDecorationRows'] = counts_by_type.get('text',0)
            if not diagnostics['apiNumericDecorationRows']:
                diagnostics['warnings'].append('No numeric type-30 asset rows. The old importer omitted homestead/decorations from its CNTC whitelist; reimport with the fixed importer or use --names.')
            # Old index versions did not have the role column.
            columns = {r[1] for r in con.execute('PRAGMA table_info(api_assets)')}
            query = API_REFERENCE_SQL if 'role' in columns else API_REFERENCE_SQL.replace('a.role', "''")
            for i, file, base, container, role, geom in con.execute(query):
                if i not in n:
                    continue
                references[i].append({'fileId':file,'baseId':base,'container':container,
                    'hasGeom':bool(geom), 'role':role or '', 'source':'api_assets'})
        else:
            diagnostics['warnings'].append('No api_assets table; use --names or import public API data.')
        if namespath is not None:
            con.execute('ATTACH DATABASE ? AS recovered', (readonly_uri(namespath),))
            keys = ('dat_path','dat_size','mft_entries')
            def meta(schema):
                return dict(con.execute(f"SELECT key,value FROM {schema}.meta WHERE key IN ('dat_path','dat_size','mft_entries')"))
            primary, recovered = meta('main'), meta('recovered')
            if any(k not in primary or primary[k] != recovered.get(k) for k in keys):
                raise ValueError('Names catalog does not match the index archive metadata; regenerate it for this DAT.')
            diagnostics['namesCatalogUsed'] = True
            diagnostics['namesDecorationRows'] = 0
            for i,file,base,container,pack,uid,txt,label,oldbase,geom in con.execute(NAMES_REFERENCE_SQL):
                diagnostics['namesDecorationRows'] += 1
                if i not in n:
                    continue
                valid = base is not None and base == oldbase
                references[i].append({'fileId':file, 'baseId':base if valid else None,
                    'container':container if valid else None,'hasGeom':bool(geom and valid),
                    'role':'','source':'cntc', 'packBase':pack,'uid':uid,'textId':txt,
                    'localizedName':label, 'catalogBaseId':oldbase, 'catalogMappingMatches':valid})
        result = []
        for i, count in sorted(n.items()):
            refs = sorted(references[i], key=lambda r:(r['fileId'] or 0,r['source'],r.get('packBase',0) or 0,r.get('uid',0) or 0,r['role']))
            candidates = {}
            for ref in refs:
                if ref['baseId'] is None or ref['container'] != 'MODL' or not ref['hasGeom']:
                    continue
                key = (ref['baseId'],ref['fileId'])
                c = candidates.setdefault(key, {'fileId':ref['fileId'],'baseId':ref['baseId'],
                                                 'role':'','sources':[],'roles':[]})
                if ref['source'] not in c['sources']:
                    c['sources'].append(ref['source'])
                if ref['role'] and ref['role'] not in c['roles']:
                    c['roles'].append(ref['role'])
                    c['role'] = c['role'] or ref['role']
            distinct = {key[0] for key in candidates}
            status = 'unique-base-candidate' if len(distinct)==1 else 'ambiguous' if distinct else 'unresolved'
            row = {'id':i,'name':names.get(i,''),'count':count,'status':status,
                   'candidates':[candidates[k] for k in sorted(candidates)],'references':refs}
            if not distinct:
                row['unresolvedReason'] = ('no-indexed-references' if not refs else
                     'no-archive-target' if not any(r['baseId'] is not None for r in refs) else
                     'no-direct-model-with-geometry')
            result.append(row)
        diagnostics['referenceContainerHistogram'] = dict(Counter(
            r['container'] or '(unmapped)' for row in result for r in row['references']))
        diagnostics['unresolvedReasonCounts'] = dict(Counter(
            row['unresolvedReason'] for row in result if row['status']=='unresolved'))
        return {'uniqueDecorationIds':len(n),'statusCounts':dict(Counter(x['status'] for x in result)),
                'placementStatusCounts':{status:sum(x['count'] for x in result if x['status']==status)
                                         for status in sorted({x['status'] for x in result})},
                'diagnostics':diagnostics,
                'note':'Direct references only, not proof of exact model/variant selection. Non-model references may require following another schema.',
                'decorations':result}
    finally:
        con.close()


def preview_manifest(layout, report, map_file_id, map_base_id):
    """Internal Castlemist scene transport; never used as game XML."""
    map_id = uint(layout['attributes'].get('mapId'), 'mapId')
    map_file_id = uint(map_file_id, 'mapFileId')
    map_base_id = uint(map_base_id, 'mapBaseId')
    if not (map_id and map_file_id and map_base_id):
        raise ValueError('Map identifiers must be nonzero')
    if layout['attributes'].get('type', '0') != '0':
        raise ValueError('Only full-map type 0 layouts are supported for preview')
    if len(layout['props']) > 10000:
        raise ValueError('Preview exceeds local 10000-placement limit')
    expected = counts(layout)
    resolved = {}
    for row in report['decorations']:
        i = uint(row['id'], 'decorationId')
        if i not in expected or i in resolved or row['count'] != expected[i]:
            raise ValueError('Resolver report does not match layout IDs/counts')
        candidates = [(uint(c['fileId'], 'fileId'), uint(c['baseId'], 'baseId'))
                      for c in row['candidates']]
        if (row['status'] != 'unique-base-candidate' or not candidates or
                len({b for _, b in candidates}) != 1 or not all(f and b for f, b in candidates)):
            raise ValueError(f'Decoration {i} has no unique model base candidate')
        # Different File IDs may alias the same archive entry. Choose deterministically.
        resolved[i] = min(candidates)
    if set(resolved) != set(expected):
        raise ValueError('Resolver report does not cover every decoration ID')
    rows = [f'CMHOMESTEAD1 {map_id} {map_file_id} {map_base_id} {len(layout["props"])}']
    for p in layout['props']:
        fid, base = resolved[p['id']]
        scale = number_text(p.get('scl', '1'), 'scl')
        if decimal(scale, 'scl') <= 0:
            raise ValueError('Preview scale must be positive')
        transform = vector(p['pos'], 'pos') + vector(p['rot'], 'rot') + [scale]
        rows.append(' '.join([str(p['id']), str(fid), str(base), *transform,
                              '1' if p.get('childrenXml') else '0']))
    return '\n'.join(rows) + '\n'


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    sub=parser.add_subparsers(dest='command', required=True)
    for name in ('inspect','decode','encode','translate','resolve','payloads','scene'):
        p=sub.add_parser(name)
        p.add_argument('input', type=Path)
        if name in ('decode','encode','translate','scene'):
            p.add_argument('--out',type=Path,required=True)
            p.add_argument('--force',action='store_true',help='replace an existing output (never the input)')
        else:
            p.add_argument('--out',type=Path)
        if name=='translate':
            p.add_argument('--delta',nargs=3,required=True,metavar=('X','Y','Z'))
            p.add_argument('--snap-position',action='store_true',help='snap new positions to the observed 1/256 grid')
        elif name=='scene':
            p.add_argument('--models', type=Path, required=True)
            p.add_argument('--map-file-id', type=int, required=True)
            p.add_argument('--map-base-id', type=int, required=True)
        elif name=='resolve':
            p.add_argument('--index',type=Path,required=True)
            p.add_argument('--names',type=Path,help='matching gw2names catalog (optional; does not require API import)')
    args=parser.parse_args(argv)
    try:
        if args.command=='encode':
            obj=json.loads(read_text(args.input))
            save(args.out,encode(obj),args.input,args.force)
        else:
            layout=load(args.input)
            if args.command=='decode':
                save(args.out,dump_json(layout),args.input,args.force)
            elif args.command=='scene':
                report = json.loads(read_text(args.models))
                manifest = preview_manifest(layout, report, args.map_file_id, args.map_base_id)
                if args.out.resolve() == args.models.resolve():
                    raise ValueError('Refusing to overwrite resolver report')
                save(args.out, manifest, args.input, args.force)
            elif args.command=='translate':
                save(args.out,encode(translate(layout,args.delta,args.snap_position)),args.input,args.force)
            else:
                result=(summary(layout) if args.command=='inspect' else
                        inspect_payloads(layout) if args.command=='payloads' else resolve(layout,args.index,args.names))
                text=dump_json(result)
                if args.out:
                    save(args.out,text,args.input)
                else:
                    print(text,end='')
    except (OSError,ValueError,ET.ParseError,sqlite3.Error,InvalidOperation,OverflowError,KeyError,TypeError) as exc:
        parser.exit(2,f'error: {exc}\n')
    return 0


if __name__=='__main__':
    sys.exit(main())
