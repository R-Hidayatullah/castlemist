"""Standalone Python tests: python tests/test_homestead_layout.py"""
from pathlib import Path
from contextlib import closing
import base64
import struct
import sqlite3
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import gw2_homestead as h

XML = '''<Decorations version="1" mapId="1596" mapName="Comosus Isle" type="0">
<prop id="959" name="Beam &amp; pillar" pos="9033.757812 7811.808594 -85.171875" rot="1.055379 4.712389 4.724661" scl="1.000000"/>
<prop id="959" pos="0 0 0" rot="0 0 0" />
</Decorations>'''

class HomesteadTests(unittest.TestCase):
    def layout(self):
        return h.decode(h.parse_xml(XML))

    def test_roundtrip_and_missing_scale(self):
        d=self.layout()
        self.assertEqual(d,h.decode(h.parse_xml(h.encode(d))))
        self.assertNotIn('scl',d['props'][1])
        self.assertEqual(h.summary(d)['scaleMin'],1)
        self.assertEqual(h.counts(d),{959:2})

    def test_opaque_payload(self):
        d=self.layout()
        d['props'][0]['childrenXml']=['<payload pt="2" v="1">opaque &amp; text</payload>']
        self.assertEqual(d,h.decode(h.parse_xml(h.encode(d))))
        with self.assertRaises(ValueError): h.translate(d,['1','2','3'])

    def test_character_payload_blocks(self):
        d=self.layout()
        blocks=[bytes(range(45)),struct.pack('<7I',*range(7)),struct.pack('<28H',*range(28))]
        text=';'.join([base64.b64encode(x).decode('ascii') for x in blocks]+['statuerelax'])
        d['props'][0]['childrenXml']=[f'<payload pt="2" v="1">{text}</payload>']
        r=h.inspect_payloads(d)['payloads'][0]
        self.assertEqual(r['blockSizes'],[45,28,56])
        self.assertEqual(r['candidateSkinIds'],list(range(7)))
        self.assertEqual(r['candidateDyeGroups'][6],[24,25,26,27])
        self.assertEqual(r['animationToken'],'statuerelax')
        self.assertEqual(d,h.decode(h.parse_xml(h.encode(d))))

    def test_invalid_xml_and_numbers(self):
        with self.assertRaises(ValueError): h.parse_xml('<!DOCTYPE a [<!ENTITY z "x">]><a>&z;</a>')
        with self.assertRaises(ValueError): h.decode(h.parse_xml(XML.replace('0 0 0','NaN 0 0',1)))
        with self.assertRaises(ValueError): h.decode(h.parse_xml(XML.replace('version="1"','version="2"')))
        with self.assertRaises(ValueError): h.decode(h.parse_xml(XML.replace('0 0 0','0 0',1)))
        d=self.layout(); d['props'][0]['id']=-1
        with self.assertRaises(ValueError): h.encode(d)

    def test_translation(self):
        d=h.translate(self.layout(),['10','0','-10'],True)
        self.assertEqual(d['props'][0]['pos'],['9043.757812','7811.808594','-95.171875'])
        self.assertEqual(d['props'][1]['pos'],['10.000000','0.000000','-10.000000'])
        self.assertEqual(d['props'][0]['rot'],self.layout()['props'][0]['rot'])

    def test_resolver_keeps_ambiguity(self):
        with tempfile.TemporaryDirectory() as tmp:
            db=Path(tmp)/'index.db'
            with closing(sqlite3.connect(db)) as c, c:
                c.executescript('''CREATE TABLE api_assets(type,data_id,file_id,role);
                CREATE TABLE file_ids(file_id,base_id);
                CREATE TABLE entries(base_id,container);
                CREATE TABLE chunks(base_id,fourcc);
                INSERT INTO api_assets VALUES(30,959,100,''),(30,959,101,''),(30,959,102,'icon'),(66,959,103,'');
                INSERT INTO file_ids VALUES(100,11),(101,12),(102,13),(103,14);
                INSERT INTO entries VALUES(11,'MODL'),(12,'MODL'),(13,'PNG'),(14,'MODL');
                INSERT INTO chunks VALUES(11,'GEOM'),(12,'GEOM'),(14,'GEOM');''')
            result=h.resolve(self.layout(),db)
            self.assertEqual(result['statusCounts'],{'ambiguous':1})
            self.assertEqual([r['baseId'] for r in result['decorations'][0]['candidates']],[11,12])

    def test_resolver_explains_old_import_and_missing_geometry(self):
        with tempfile.TemporaryDirectory() as tmp:
            db=Path(tmp)/'index.db'
            with closing(sqlite3.connect(db)) as c, c:
                c.executescript("""CREATE TABLE api_assets(type,data_id,file_id,role);
                CREATE TABLE api_objects(type,data_id);
                CREATE TABLE file_ids(file_id,base_id);
                CREATE TABLE entries(base_id,container);
                CREATE TABLE chunks(base_id,fourcc);
                INSERT INTO api_objects VALUES('homestead/decorations',959);
                INSERT INTO api_assets VALUES('homestead/decorations',959,100,'icon');
                INSERT INTO file_ids VALUES(100,11);
                INSERT INTO entries VALUES(11,'');""")
            r=h.resolve(self.layout(),db)
            self.assertEqual(r['statusCounts'],{'unresolved':1})
            self.assertEqual(r['placementStatusCounts'],{'unresolved':2})
            self.assertEqual(r['diagnostics']['apiNumericDecorationRows'],0)
            self.assertEqual(r['diagnostics']['apiTextDecorationRows'],1)
            self.assertTrue(r['diagnostics']['warnings'])
            self.assertEqual(r['decorations'][0]['unresolvedReason'],'no-direct-model-with-geometry')

    def test_names_fallback_and_stale_catalog(self):
        with tempfile.TemporaryDirectory() as tmp:
            db, names=Path(tmp)/'index.db',Path(tmp)/'names.db'
            meta="""CREATE TABLE meta(key,value);
            INSERT INTO meta VALUES('dat_path','test.dat'),('dat_size','1234'),('mft_entries','20');"""
            with closing(sqlite3.connect(db)) as c, c:
                c.executescript(meta+"""CREATE TABLE file_ids(file_id,base_id);
                CREATE TABLE entries(base_id,container);
                CREATE TABLE chunks(base_id,fourcc);
                INSERT INTO file_ids VALUES(100,11),(101,12),(102,13),(103,14);
                INSERT INTO entries VALUES(11,'MODL'),(12,'prop'),(13,'MODL'),(14,'MODL');
                INSERT INTO chunks VALUES(11,'GEOM'),(13,'GEOM'),(14,'GEOM');""")
            with closing(sqlite3.connect(names)) as c, c:
                c.executescript(meta+"""CREATE TABLE refs(base_id,file_id,pack_base,type,uid,data_id,text_id);
                CREATE TABLE localized(text_id,name);
                INSERT INTO localized VALUES(1,'Beam');
                INSERT INTO refs VALUES(11,100,15,30,20,959,1),(12,101,15,30,20,959,1),
                (13,102,15,66,21,959,1),(99,103,15,30,20,959,1);""")
            r=h.resolve(self.layout(),db,names)
            self.assertEqual(r['statusCounts'],{'unique-base-candidate':1})
            self.assertEqual(r['decorations'][0]['candidates'][0]['fileId'],100)
            refs=r['decorations'][0]['references']
            self.assertEqual([x['fileId'] for x in refs],[100,101,103])
            self.assertEqual(refs[1]['container'],'prop')
            self.assertFalse(refs[2]['catalogMappingMatches'])
            self.assertEqual(refs[0]['localizedName'],'Beam')
            with closing(sqlite3.connect(names)) as c, c:
                c.execute("UPDATE meta SET value='other.dat' WHERE key='dat_path'")
            with self.assertRaisesRegex(ValueError,'does not match'):
                h.resolve(self.layout(),db,names)

    def test_preview_manifest_preserves_transform_and_rejects_ambiguity(self):
        d = self.layout()
        d['props'][0]['childrenXml'] = ['<payload pt="1" v="1">hello</payload>']
        report = {'decorations': [{'id':959,'count':2,'status':'unique-base-candidate',
                                  'candidates':[{'fileId':100,'baseId':11}]}]}
        rows = h.preview_manifest(d, report, 3718508, 215852).splitlines()
        self.assertEqual(rows[0], 'CMHOMESTEAD1 1596 3718508 215852 2')
        self.assertEqual(rows[1], '959 100 11 9033.757812 7811.808594 -85.171875 1.055379 4.712389 4.724661 1.000000 1')
        self.assertEqual(rows[2].split()[-2:], ['1','0'])
        report['decorations'][0]['candidates'].append({'fileId':101,'baseId':12})
        with self.assertRaises(ValueError): h.preview_manifest(d, report, 3718508, 215852)
        report['decorations'][0]['candidates'].pop()
        report['decorations'][0]['count'] = 1
        with self.assertRaises(ValueError): h.preview_manifest(d, report, 3718508, 215852)

    def test_output_is_not_overwritten(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'input.xml'; path.write_text(XML)
            with self.assertRaises(ValueError): h.save(path,'x',path,True)
            with self.assertRaises(FileExistsError): h.save(path,'x')
            self.assertEqual(path.read_text(),XML)

if __name__=='__main__': unittest.main()
