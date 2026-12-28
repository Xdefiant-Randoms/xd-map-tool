import json
import struct
import tempfile
import unittest
from pathlib import Path
from validate_capture import audit


class CaptureValidation(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.put('assets/models/m/m.cast', b'fixture')
        self.put('assets/models/m/_native/xmodel.bin',bytes(232))
        self.put('assets/models/m/_native/mesh.bin',bytes(64))
        self.put('assets/models/m/_native/buffer.bin',bytes(464))
        self.put('assets/models/m/_native/geometry.bin',b'')
        self.put('assets/models/m/_native/surfaces.bin',b'')
        self.put('assets/models/m/_native_materials/a/material.bin',bytes(344))
        self.put('assets/models/m/_native_materials/a/image_table.bin',b'')
        self.put('tints/shading_table.json',json.dumps({'0':{'status':'decoded'}}).encode())
        clip=bytearray(472);struct.pack_into('<H',clip,0x1ce,1)
        self.put('collision/native_world/clip_map.bin',clip)
        self.put('collision/native_world/handles.bin',bytes(4))
        world=bytearray(64);struct.pack_into('<I',world,0x30,1)
        self.put('collision/native_world/world_0.bin',world)
        instances=bytearray(80);struct.pack_into('<Q',instances,0,0x100000)
        self.put('collision/native_world/world_0_instances.bin',instances)
        shape=bytearray(96);struct.pack_into('<I',shape,0x20,1)
        self.put('collision/native_world/shape_0000000000100000.bin',shape)
        payload=bytearray(264);struct.pack_into('<Q',payload,0,8)
        self.put('collision/native_world/shape_0000000000100000_payload.bin',payload)
        self.put('collision/models.bin',b'CWCM'+struct.pack('<II',1,0))

    def put(self,name,value):
        path=self.root/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(value)

    def test_preserved_fixture(self):
        self.assertTrue(audit(self.root)['passed'])

    def test_missing_referenced_shape(self):
        (self.root/'collision/native_world/shape_0000000000100000.bin').unlink()
        self.assertFalse(audit(self.root)['passed'])

    def test_truncated_native_mesh(self):
        self.put('assets/models/m/_native/buffer.bin',bytes(100))
        self.assertFalse(audit(self.root)['passed'])

    def test_unresolved_material(self):
        self.put('tints/shading_table.json',b'{"0":{"status":"instance_unreadable"}}')
        self.assertFalse(audit(self.root)['passed'])

    def test_truncated_collision(self):
        self.put('collision/native_world/shape_0000000000100000_payload.bin',bytes(12))
        self.assertFalse(audit(self.root)['passed'])


    def test_reveal_defaults_cannot_hide_missing_capture(self):
        self.put('tints/shading_table.json',json.dumps({'0':{'status':'decoded_legacy',
            'alpha':{'formula':'reveal','params':{}}}}).encode())
        result = audit(self.root)
        self.assertFalse(result['passed'])
        self.assertEqual(result['counts']['incomplete_material_parameters'], 1)

    def test_captured_zero_and_false_are_valid(self):
        self.put('tints/shading_table.json',json.dumps({'0':{'status':'decoded_legacy',
            'shader_constants':{'alphaRevealRamp':0., 'alphaRevealSoftEdge':1., 'invertRevealMap':False},
            'alpha':{'formula':'reveal','params':{}}}}).encode())
        self.assertTrue(audit(self.root)['passed'])

    def test_missing_cutout_scalar_is_rejected(self):
        self.put('tints/shading_table.json',json.dumps({'0':{'status':'decoded',
            'alpha_test':{'formula':'product','factors':[{'const':'alphaScalar'}],'params':{}}}}).encode())
        self.assertFalse(audit(self.root)['passed'])


if __name__=='__main__': unittest.main()
