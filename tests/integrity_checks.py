"""Compare inode verification results and make a one-byte xv6 image fixture."""

from collections import namedtuple
from pathlib import Path
import shutil
import struct
import subprocess

from manifest_checks import trusted_entries


HEADING = "Inode Integrity Self Test"
BSIZE = 1024
NDIRECT = 11
DINODE = struct.Struct("<4HI13I")
METADATA = struct.Struct("<3H58s")
DIRENT = struct.Struct("<H14s")
INDIRECT = struct.Struct("<256I")
INODE_SIZES = {0x10203041: 64, 0x10203042: 128}
Inode = namedtuple("Inode", "kind size pointers metadata")


class Xv6Image:
    def __init__(self, disk):
        self.disk = disk
        image_bytes = disk.seek(0, 2)
        self.magic, self.blocks, _, self.ninodes, _, _, self.inodestart, self.bmapstart = (
            struct.unpack("<8I", self.read(BSIZE, 32))
        )
        self.inode_size = INODE_SIZES.get(self.magic)
        if self.inode_size is None or self.blocks * BSIZE != image_bytes:
            raise RuntimeError("unexpected xv6 fixture disk format")

    def read(self, offset, length):
        self.disk.seek(offset)
        data = self.disk.read(length)
        if len(data) != length:
            raise RuntimeError("short read from fixture image")
        return data

    def inode(self, inum):
        if not 0 < inum < self.ninodes:
            raise RuntimeError(f"invalid fixture inode number {inum}")
        raw = self.read(self.inodestart * BSIZE + inum * self.inode_size, self.inode_size)
        kind, _, _, _, size, *pointers = DINODE.unpack_from(raw)
        metadata = METADATA.unpack_from(raw, DINODE.size) if self.inode_size == 128 else None
        return Inode(kind, size, pointers, metadata)

    def block(self, address):
        if not 0 < address < self.blocks:
            raise RuntimeError("invalid block address in fixture image")
        return self.read(address * BSIZE, BSIZE)

    def file_blocks(self, inode):
        count = (inode.size + BSIZE - 1) // BSIZE
        nindirect = BSIZE // 4
        if count > NDIRECT + nindirect + nindirect ** 2:
            raise RuntimeError("invalid file size in fixture image")
        addresses = inode.pointers[:NDIRECT]
        if count > NDIRECT:
            addresses.extend(INDIRECT.unpack(self.block(inode.pointers[NDIRECT])))
        if count > NDIRECT + nindirect:
            outer = INDIRECT.unpack(self.block(inode.pointers[NDIRECT + 1]))
            for address in outer:
                addresses.extend(INDIRECT.unpack(self.block(address)))
                if len(addresses) >= count:
                    break
        addresses = addresses[:count]
        if any(not 0 < address < self.blocks for address in addresses):
            raise RuntimeError("invalid data block in fixture image")
        return addresses

    def contents(self, inode, addresses):
        return b"".join(self.block(address) for address in addresses)[:inode.size]

    def root_entries(self, root, addresses):
        return [(index, inum, raw.rstrip(b"\0")) for index, (inum, raw) in
                enumerate(DIRENT.iter_unpack(self.contents(root, addresses))) if inum]


def check_kernel_integrity(boot, changed_cat):
    entries = trusted_entries()
    if changed_cat and not any(name == "cat" for name, _ in entries):
        raise RuntimeError("tamper comparison requires /cat in conf/trusted.list")
    expected = []
    for name, _ in entries:
        size = Path(f"user/_{name}").stat().st_size
        result = "digest-mismatch" if changed_cat and name == "cat" else "ok"
        expected.append(f"integrity: /{name} size={size} result={result}")
    expected.extend((
        "[PASS] Locks and repeated checks",
        "[PASS] Size, last digest byte and missing record",
        "[PASS] Invalid inode, directory and missing path",
    ))
    _, heading, rest = boot.partition(HEADING + "\n")
    actual = rest.splitlines()[:len(expected)]
    if not heading or actual != expected:
        raise RuntimeError(f"unexpected inode integrity result\nExpected: {expected}\nActual: {actual}\n{boot}")
    print(heading + "\n".join(actual), flush=True)


def sha256_file(path):
    return subprocess.check_output(["sha256sum", "--", path], text=True).split()[0]


def patch_image(original, changed, name, *, missing=False):
    # Work on a private copy of the current mkfs image.
    shutil.copyfile(original, changed)
    with changed.open("r+b") as disk:
        image = Xv6Image(disk)
        root = image.inode(1)
        if root.kind != 1:
            raise RuntimeError("fixture root is not a directory")
        root_addresses = image.file_blocks(root)
        names = image.root_entries(root, root_addresses)
        target = name.encode("ascii")
        matches = [(index, inum) for index, inum, raw in names if raw == target]
        if len(matches) != 1:
            raise RuntimeError(f"fixture must contain one /{name} entry")
        index, inum = matches[0]
        inode = image.inode(inum)
        if inode.kind != 2:
            raise RuntimeError(f"fixture /{name} is not a regular file")
        size = inode.size
        addresses = image.file_blocks(inode)
        payload = image.contents(inode, addresses)
        if not payload.startswith(b"\x7fELF") or payload != Path(f"user/_{name}").read_bytes():
            raise RuntimeError(f"fixture /{name} does not match the original ELF")
        if missing:
            # Rename one root dirent byte. The inode and its links stay valid.
            if any(raw == b"~" + target[1:] for _, _, raw in names):
                raise RuntimeError("fixture rename would collide")
            block, offset = divmod(index * DIRENT.size + 2, BSIZE)
            disk_offset = root_addresses[block] * BSIZE + offset
            before, after = target[0], ord("~")
        else:
            block, offset = divmod(size - 1, BSIZE)
            disk_offset = addresses[block] * BSIZE + offset
            before, after = payload[-1], payload[-1] ^ 1
        if image.read(disk_offset, 1) != bytes([before]):
            raise RuntimeError("fixture byte did not match")
        disk.seek(disk_offset)
        disk.write(bytes([after]))

    # Compare full images to ensure no other data or metadata changed.
    if original.stat().st_size != changed.stat().st_size:
        raise RuntimeError("image copy changed size")
    chunk_size = 1024 * 1024
    with original.open("rb") as base, changed.open("rb") as fixture:
        for pos in range(0, original.stat().st_size, chunk_size):
            expected = bytearray(base.read(chunk_size))
            if pos <= disk_offset < pos + len(expected):
                expected[disk_offset - pos] = after
            if fixture.read(chunk_size) != expected:
                raise RuntimeError("fixture image differs outside the selected byte")
    location = "root directory entry" if missing else f"file offset={size - 1}"
    print(f"[PASS] /{name} size={size}; {location}, "
          f"image offset={disk_offset}, byte=0x{before:02x}->0x{after:02x}; "
          "exactly one disk byte changed", flush=True)
