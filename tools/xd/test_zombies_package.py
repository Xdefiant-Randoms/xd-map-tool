import hashlib
import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("zombies_package", Path(__file__).with_name("zombies_package.py"))
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)


def fixture():
    uid = bytes.fromhex("00112233445566778899AABBCCDDEEFF")
    collision = b"XDCL" + struct.pack("<I", 1) + uid + struct.pack("<6fII", 0, 0, 0, 4, 0, 4, 3, 1)
    collision += struct.pack("<9f3IB", 0, 0, 0, 4, 0, 0, 0, 0, 4, 0, 1, 2, 3)
    collision += b"\0" * (-len(collision) % 4)
    navigation = struct.pack("<I6fI3I", 2, 1, 0, 1, 2, 0, 1, 1, 0, 1, 0)
    payloads = [(b"ZMOD", b"mode"), (b"ZSCR", b"script"), (b"ZPLC", struct.pack("<I5f", 1, 10, 20, 30, 1, 0)),
                (b"XCOL", collision), (b"WAYP", navigation)]
    result = bytearray(80 + 64 * len(payloads))
    result[:4] = b"XDMP"
    struct.pack_into("<III", result, 4, 1, 0, len(payloads))
    result[16:32] = bytes.fromhex("00112233445566778899AABBCCDDEEFF")
    result[32:48] = bytes.fromhex("71D852A85FB2F6030004321A380434F7")
    for index, (kind, data) in enumerate(payloads):
        result += b"\0" * (-len(result) % 16)
        offset = len(result)
        result += data
        at = 80 + 64 * index
        struct.pack_into("<4sIQQQ", result, at, kind, 0, offset, len(data), len(data))
        result[at + 32:at + 64] = hashlib.sha256(data).digest()
    result[48:80] = hashlib.sha256(result[80 + 64 * len(payloads):]).digest()
    return result


class PackageTests(unittest.TestCase):
    def test_identity_placement_and_install(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sample.xdmap"
            path.write_bytes(fixture())
            content = package.inspect_package(path)
            package.verify_placement(content, content["uid"], content["world"], (10, 20, 30))
            for uid, world, offset in [("F" * 32, content["world"], (10, 20, 30)),
                                        (content["uid"], "F" * 32, (10, 20, 30)),
                                        (content["uid"], content["world"], (11, 20, 30))]:
                with self.assertRaises(ValueError):
                    package.verify_placement(content, uid, world, offset)
            name, digest = package.install_package(content, str(Path(directory) / "maps"))
            self.assertEqual(digest, hashlib.sha256((Path(directory) / "maps" / name).read_bytes()).digest())
            self.assertEqual((Path(directory) / "collision" / (content["uid"] + ".xdcol")).read_bytes(), content["collision"])
            nav = (Path(directory) / "collision" / (content["uid"] + ".xdnav")).read_bytes()
            self.assertEqual(nav[:8], b"XDNV\x01\x00\x00\x00")
            self.assertEqual(nav[8:24].hex().upper(), content["uid"])
            self.assertEqual(struct.unpack_from("<4I", nav, 24), (2, 0, 1, 2))
            self.assertEqual(len(nav), 40 + 2 * 28 + 40 + 2 * 12)
            self.assertEqual(nav[40:56], nav[96:112])
            self.assertEqual(nav[68:84], nav[112:128])
            self.assertEqual(struct.unpack_from("<II", nav, 128), (1, 2))
            package.install_package(content, str(Path(directory) / "maps"))

    def test_preserves_existing_collision_and_navigation(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sample.xdmap"
            path.write_bytes(fixture())
            content = package.inspect_package(path)
            maps = str(Path(directory) / "maps")
            for target, _ in package.world_targets(content, maps):
                target = Path(target)
                target.parent.mkdir(exist_ok=True)
                target.write_bytes(b"existing user asset")
                with self.assertRaises(ValueError):
                    package.install_package(content, maps)
                self.assertEqual(target.read_bytes(), b"existing user asset")
                self.assertFalse((Path(maps) / (content["uid"].lower() + ".xdmap")).exists())
                target.unlink()

    def test_rejects_bad_collision_and_navigation(self):
        uid = bytes.fromhex("00112233445566778899AABBCCDDEEFF")
        with self.assertRaises(ValueError):
            package.validate_collision(b"XDCL", uid)
        invalid_mesh = b"XDCL" + struct.pack("<I", 1) + uid + struct.pack("<6fII", 0, 0, 0, 1, 1, 1, 3, 1)
        invalid_mesh += struct.pack("<9f3IB", 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 999, 3)
        invalid_mesh += b"\0" * (-len(invalid_mesh) % 4)
        with self.assertRaises(ValueError):
            package.validate_collision(invalid_mesh, uid)
        for endpoint, kind, coordinate in [(9, 0, 0), (1, 1, 0), (1, 0, float("nan")), (1, 0, 8193)]:
            nav = struct.pack("<I6fI3I", 2, coordinate, 0, 0, 1, 0, 0, 1, 0, endpoint, kind)
            with self.assertRaises(ValueError):
                package.convert_navigation(nav, uid)

    def test_corrupt_headers_sections_and_overlap(self):
        good = fixture()
        cases = [good[:length] for length in (0, 79, 100, len(good) - 1)]
        broken = good.copy()
        broken[-1] ^= 1
        cases.append(broken)
        broken = good.copy()
        struct.pack_into("<Q", broken, 80 + 64 + 8, 272)
        cases.append(broken)
        broken = good.copy()
        struct.pack_into("<I", broken, 80 + 4, 1)
        cases.append(broken)
        broken = good.copy()
        broken[80 + 64:80 + 64 + 4] = b"ZMOD"
        cases.append(broken)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sample.xdmap"
            for broken in cases:
                path.write_bytes(broken)
                with self.assertRaises(ValueError):
                    package.inspect_package(path)


if __name__ == "__main__":
    unittest.main()
