import hashlib
import math
import os
import struct
import tempfile


def inspect_package(path):
    with open(path, "rb") as stream:
        data = stream.read(64 * 1024 * 1024 + 1)
    if len(data) < 80 or len(data) > 64 * 1024 * 1024 or data[:4] != b"XDMP":
        raise ValueError("invalid Zombies XDMP package")
    version, flags, count = struct.unpack_from("<III", data, 4)
    start = 80 + 64 * count
    if version != 1 or flags or count > 128 or start > len(data):
        raise ValueError("unsupported Zombies package header")
    if hashlib.sha256(data[start:]).digest() != data[48:80]:
        raise ValueError("Zombies package content hash mismatch")
    sections = {}
    ranges = []
    for index in range(count):
        at = 80 + 64 * index
        kind, codec, offset, size, raw_size = struct.unpack_from("<4sIQQQ", data, at)
        if codec or size != raw_size or offset < start or offset % 16 or offset + size > len(data) or kind in sections:
            raise ValueError("invalid Zombies package section table")
        if any(offset < end and offset + size > begin for begin, end in ranges):
            raise ValueError("overlapping Zombies package sections")
        section = data[offset:offset + size]
        if hashlib.sha256(section).digest() != data[at + 32:at + 64]:
            raise ValueError("Zombies package section hash mismatch")
        sections[kind] = section
        ranges.append((offset, offset + size))
    if not all(kind in sections for kind in (b"ZMOD", b"ZSCR", b"ZPLC", b"XCOL", b"WAYP")):
        raise ValueError("Zombies package needs ZMOD, ZSCR, placement provenance ZPLC, XCOL and WAYP")
    if len(sections[b"ZPLC"]) != 24:
        raise ValueError("invalid Zombies placement provenance")
    schema, x, y, z, scale, yaw = struct.unpack("<I5f", sections[b"ZPLC"])
    if schema != 1 or not all(math.isfinite(value) for value in (x, y, z, scale, yaw)):
        raise ValueError("unsupported Zombies placement provenance")
    uid = data[16:32]
    collision = validate_collision(sections[b"XCOL"], uid)
    navigation = convert_navigation(sections[b"WAYP"], uid)
    return {"path": os.path.abspath(path), "uid": uid.hex().upper(),
            "world": data[32:48].hex().upper(), "offset": (x, y, z), "scale": scale,
            "yaw": yaw, "sha256": hashlib.sha256(data).digest(),
            "collision": collision, "navigation": navigation}


def validate_collision(data, map_uid):
    if len(data) < 56 or data[:4] != b"XDCL" or struct.unpack_from("<I", data, 4)[0] != 1 or data[8:24] != map_uid:
        raise ValueError("XCOL is not a version 1 collision bake for this map UID")
    bounds = struct.unpack_from("<6f", data, 24)
    vertices, triangles = struct.unpack_from("<II", data, 48)
    used = 56 + vertices * 12 + triangles * 13
    if vertices < 3 or not triangles or len(data) != ((used + 3) & ~3):
        raise ValueError("XCOL needs a nonempty collision mesh with exact counts")
    if any(not math.isfinite(value) for value in bounds) or any(bounds[axis] > bounds[axis + 3] for axis in range(3)):
        raise ValueError("XCOL has invalid collision bounds")
    index_start = 56 + vertices * 12
    flag_start = index_start + triangles * 12
    for position in struct.iter_unpack("<3f", data[56:index_start]):
        if any(not math.isfinite(value) or abs(value) > 1000000 for value in position):
            raise ValueError("XCOL has nonfinite or excessive coordinates")
    for triangle in struct.iter_unpack("<3I", data[index_start:flag_start]):
        if any(index >= vertices for index in triangle):
            raise ValueError("XCOL has an out-of-range vertex index")
    flags = data[flag_start:used]
    if any(flag & ~7 for flag in flags) or not any(flag & 2 for flag in flags) or any(data[used:]):
        raise ValueError("XCOL needs player collision and valid flags/padding")
    return data


def convert_navigation(data, map_uid):
    if len(data) < 8:
        raise ValueError("WAYP is truncated")
    count = struct.unpack_from("<I", data)[0]
    links_at = 4 + count * 12
    if count < 2 or count > 20000 or links_at + 4 > len(data):
        raise ValueError("WAYP requires 2..20000 nodes")
    link_count = struct.unpack_from("<I", data, links_at)[0]
    if not link_count or link_count > 20000 or links_at + 4 + link_count * 12 != len(data):
        raise ValueError("WAYP requires 1..20000 links with exact counts")
    nodes = list(struct.iter_unpack("<3f", data[4:links_at]))
    if any(not math.isfinite(value) or abs(value) > 8192 for node in nodes for value in node):
        raise ValueError("WAYP coordinates exceed the server XDNV range of +/-8192 metres")
    identifiers = [hashlib.sha256(b"zombies-waypoint-v1" + map_uid + struct.pack("<I", index)).digest()[:16] for index in range(count)]
    if len(set(identifiers)) != count:
        raise ValueError("WAYP generated duplicate waypoint identities")
    links = []
    unique = set()
    for start, end, kind in struct.iter_unpack("<3I", data[links_at + 4:]):
        pair = tuple(sorted((start, end)))
        if start >= count or end >= count or start == end or kind != 0 or pair in unique:
            raise ValueError("WAYP requires unique walk links with valid endpoints and kind 0")
        unique.add(pair)
        links.append((start, end))
    out = bytearray(b"XDNV" + struct.pack("<I", 1) + map_uid + struct.pack("<4I", count, 0, len(links), len(links) * 2))
    for identifier, point in zip(identifiers, nodes):
        out += identifier + struct.pack("<3f", *point)
    for start, end in links:
        out += identifiers[start] + identifiers[end] + struct.pack("<II", 1, 2)
    for start, end in links:
        out += struct.pack("<3f", *nodes[start]) + struct.pack("<3f", *nodes[end])
    return bytes(out)


def atomic_write(destination, data):
    directory = os.path.dirname(destination)
    os.makedirs(directory, exist_ok=True)
    descriptor, temporary = tempfile.mkstemp(prefix=".zombies-", dir=directory)
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, destination)
    finally:
        if os.path.exists(temporary):
            os.remove(temporary)


def world_targets(package, maps_directory):
    directory = os.path.join(os.path.dirname(os.path.abspath(maps_directory)), "collision")
    return [(os.path.join(directory, package["uid"] + ".xdcol"), package["collision"]),
            (os.path.join(directory, package["uid"] + ".xdnav"), package["navigation"])]


def check_world_targets(package, maps_directory):
    for destination, data in world_targets(package, maps_directory):
        if os.path.exists(destination):
            with open(destination, "rb") as stream:
                existing = stream.read(len(data) + 1)
            if existing != data:
                raise ValueError("preserving existing server world asset: " + destination + "; use a new custom map UID for a changed collision/navigation bake")


def verify_placement(package, map_uid, world_uid, offset):
    if package["uid"] != map_uid.upper() or package["world"] != world_uid.upper():
        raise ValueError("Zombies package map/world UID does not match the geometry build")
    if abs(package["scale"] - 1.0) > 1e-6 or abs(package["yaw"]) > 1e-6:
        raise ValueError("the current custom geometry builder requires Zombies placement scale 1 and yaw 0")
    if any(not abs(expected - actual) <= 0.002 for expected, actual in zip(package["offset"], offset)):
        raise ValueError("Zombies package placement does not match the geometry build; use xd_meta.json offset in project import placement and rebuild the package")


def install_package(package, directory):
    filename = package["uid"].lower() + ".xdmap"
    destination = os.path.join(directory, filename)
    os.makedirs(directory, exist_ok=True)
    with open(package["path"], "rb") as stream:
        data = stream.read(64 * 1024 * 1024 + 1)
    digest = hashlib.sha256(data).digest()
    if digest != package["sha256"]:
        raise ValueError("Zombies package changed after validation")
    check_world_targets(package, directory)
    if os.path.normcase(os.path.abspath(destination)) != os.path.normcase(package["path"]):
        atomic_write(destination, data)
    for target, artifact in world_targets(package, directory):
        if not os.path.exists(target):
            atomic_write(target, artifact)
    return filename, digest
