"""This tool lists and extracts the files in the .sdf archives of Ground Control.

The game keeps its data in .sdf archives. The simulator reads the maps (`*.SLP` in `Missions.sdf`)
and the unit values (`ENTFILES/*.ENT` in `Data0.sdf`, `DATA1.sdf` and `DATA2.sdf`) from copies
that this tool extracts. The tool reads the archives in the same way as gc.exe, and
docs/game/application.md describes the format in the section "Archive format (.sdf)".

Usage:
  python -I tools/common/sdf.py list    <archive.sdf>
  python -I tools/common/sdf.py extract <archive.sdf> <out_dir> [name_regex]

`list` prints the size, the offset and the path of each file in the archive. `extract` writes
the files below `out_dir`. With `name_regex`, it writes only the files with a path that contains
a match for `name_regex`, and the match ignores upper and lower case.
"""
import re
import struct
import sys
import zlib
from pathlib import Path

COMMON_DIR = Path(__file__).resolve().parent  # The shared readers are in this folder.
sys.path.insert(0, str(COMMON_DIR))
from binary_files import read_u32  # noqa: E402

# An archive starts with a u32 (an unsigned 32-bit number) called the magic. `Archive::Open`
# (0x410dc0) in gc.exe reads it. The low 24 bits of the magic are the bytes "RYS", and its top byte
# selects the mode. The low 6 bits of the mode are the archive version. Each mode maps to a
# set of flags in the game. The flags say whether file data is encrypted, compressed or plain.
ARCHIVE_MAGIC = 0x535952  # The low 24 bits of the magic are this value, "RYS".
MAGIC_MASK = 0xFFFFFF  # This mask keeps the low 24 bits of the magic.
MODE_SHIFT = 24  # The mode is the top byte of the magic.
VERSION_MASK = 0x3F  # This mask keeps the version, the low 6 bits of the mode.
PLAIN_FLAG = 0x40  # With this flag, file data is plain.
ENCRYPTED_FLAG = 0x08  # With this flag, file data is encrypted.
COMPRESSED_FLAG = 0x80  # With this flag, file data is a u32 plain size, then a zlib stream.
FLAGS_BY_MODE = {
    0x07: PLAIN_FLAG,
    0x87: COMPRESSED_FLAG,
    0xC7: COMPRESSED_FLAG | ENCRYPTED_FLAG,
    0x47: ENCRYPTED_FLAG,
}
LAST_SHORT_HEADER_VERSION = 5  # Later versions store the archive size after the magic.
SHORT_HEADER_SIZE = 4  # The header of older versions holds only the magic.
LONG_HEADER_SIZE = 8  # The header of later versions holds the magic and the archive size.

# A directory block starts with one u32 offset per entry, counted from the start of the block. An
# entry is a u32 size, a u32 offset from the start of the archive, a u8 flags byte, and then the
# name. The name ends with a NUL byte. For a subdirectory, the size is its entry count.
ENTRY_FORMAT = "<IIB"  # Fields: size, offset, flags.
ENTRY_NAME_OFFSET = 9  # The name starts after the size, the offset and the flags.
DIRECTORY_ENTRY_FLAG = 1  # With this flag, the entry is a subdirectory.

# `Decrypt` (0x410b80) in gc.exe decrypts with a rolling XOR over 32-bit words: it XORs each word
# with a key, and then it changes the key. A salt is a fixed number that is mixed into the key.
KEY_SALT_BY_VERSION = {5: 0x7E183C5A, 6: 0x7E183C5A, 7: 0x6D3AE31B}  # Salt per archive version.
WORD_SIZE = 4  # A word, a u32, has this many bytes.
WORD_BITS = 32  # A word has this many bits.
WORD_MASK = 0xFFFFFFFF  # This mask keeps the low 32 bits of a number.
ROTATION_MASK = WORD_BITS - 1  # The key rotates by its low 5 bits, from 0 to 31 bits.


def decrypt(data, version):
    """`decrypt` returns `data` decrypted as one block, as `Decrypt` (0x410b80) in gc.exe does it.

    Inputs: The key starts from the block length. Callers must pass a block as a whole, with the
      length that the game reads it with; a part of it would give a different key.
    Edge case: The bytes of a trailing partial word stay as they are.
    """

    # For a version in `KEY_SALT_BY_VERSION`, the key starts as the bitwise NOT of the length,
    # XORed with the version's salt. For other versions, it starts as the version number.
    length = len(data)
    if version in KEY_SALT_BY_VERSION:
        key = (~length & WORD_MASK) ^ KEY_SALT_BY_VERSION[version]
    else:
        key = version

    # XOR each whole word with the key. Then rotate the key right by its low 5 bits, and XOR it
    # with the byte count from the start of that word to the end of the block.
    decrypted = bytearray(data)
    remaining_bytes = length
    offset = 0
    while remaining_bytes >= WORD_SIZE:
        word = read_u32(decrypted, offset)
        struct.pack_into("<I", decrypted, offset, word ^ key)
        bits = key & ROTATION_MASK
        rotated_key = ((key >> bits) | (key << (WORD_BITS - bits))) & WORD_MASK
        key = rotated_key ^ remaining_bytes
        remaining_bytes -= WORD_SIZE
        offset += WORD_SIZE
    return bytes(decrypted)


class Archive:
    """`Archive` is an open .sdf archive.

    Edge case: The constructor raises `ValueError` when the low 24 bits of the first u32 of the
      file are not "RYS".
    """

    def __init__(self, path):
        """`__init__` opens the archive at `path`, and reads its version and flags."""

        # Read the magic. Unlike the directory, it is not encrypted.
        self.file = open(path, "rb")
        magic = read_u32(self.file.read(WORD_SIZE), 0)
        if magic & MAGIC_MASK != ARCHIVE_MAGIC:
            raise ValueError(f"{path}: not an .sdf archive")

        # Find the version, the flags and the start of the root directory.
        mode = magic >> MODE_SHIFT
        self.version = mode & VERSION_MASK
        self.flags = FLAGS_BY_MODE[mode]
        has_long_header = self.version > LAST_SHORT_HEADER_VERSION
        self.directory_offset = LONG_HEADER_SIZE if has_long_header else SHORT_HEADER_SIZE

    def read(self, count):
        """`read` returns the next `count` bytes of the directory, decrypted as one block."""
        return decrypt(self.file.read(count), self.version)

    def read_word(self):
        """`read_word` returns the next u32 of the directory, decrypted as a block of its own."""
        return read_u32(self.read(WORD_SIZE), 0)

    def list_entries(self, prefix=""):
        """`list_entries` yields `(path, size, offset)` for every file in the archive.

        Inputs: `prefix` goes in front of every path.
        """

        # The root directory is a u32 entry count, then a block like that of a subdirectory.
        self.file.seek(self.directory_offset)
        count = self.read_word()
        yield from self._walk(count, prefix)

    def _walk(self, entry_count, prefix):
        """`_walk` yields the files of the block at the file position, then of its subdirectories.

        Inputs: `entry_count` is the number of entries in the block, and `prefix` is the path of
          the directory. `_walk` puts `prefix` in front of each name.
        """

        # Read the u32 block size, then the block.
        block_size = self.read_word()
        block = self.read(block_size)

        # Yield the files, and keep the subdirectories for later.
        subdirectories = []
        for entry_index in range(entry_count):
            entry_start = read_u32(block, WORD_SIZE * entry_index)
            fields = struct.unpack_from(ENTRY_FORMAT, block, entry_start)
            entry_size, entry_offset, flags = fields
            name_start = entry_start + ENTRY_NAME_OFFSET
            end = block.index(b"\0", name_start)
            name = block[name_start:end].decode("latin1")
            path = prefix + name
            if flags & DIRECTORY_ENTRY_FLAG:
                subdirectories.append((path + "/", entry_size, entry_offset))
            else:
                yield path, entry_size, entry_offset

        # Walk each subdirectory. Its u32 block size is at the archive offset that its entry holds.
        for subdirectory_prefix, subdirectory_entry_count, subdirectory_offset in subdirectories:
            self.file.seek(subdirectory_offset)
            yield from self._walk(subdirectory_entry_count, subdirectory_prefix)

    def read_entry_data(self, size, offset):
        """`read_entry_data` returns the bytes of a file, decrypted and unpacked as the flags say.

        Inputs: `size` and `offset` are the values that `list_entries` gives for the file.
        """

        # Read the stored bytes. When the archive is encrypted, decrypt them as one block.
        self.file.seek(offset)
        data = self.file.read(size)
        if self.flags & ENCRYPTED_FLAG:
            data = decrypt(data, self.version)

        # Unpack the zlib stream that follows the u32 plain size.
        if self.flags & COMPRESSED_FLAG:
            plain_size = read_u32(data, 0)
            data = zlib.decompress(data[WORD_SIZE:])
            unpacked_size = len(data)
            assert unpacked_size == plain_size, (unpacked_size, plain_size)
        return data


def print_listing(archive, entries):
    """`print_listing` prints the size, the offset and the path of each entry, then a summary.

    Inputs: `entries` is the list of `(path, size, offset)` from `Archive.list_entries`.
    """
    for path, size, offset in entries:
        print(f"{size:10d} {offset:#010x} {path}")
    print(f"{len(entries)} files, version {archive.version}, flags {archive.flags:#x}")


def extract_files(archive, entries, output_dir, pattern):
    """`extract_files` writes entries to files in the folders of the archive below `output_dir`.

    Inputs: `entries` is the list from `Archive.list_entries`. When `pattern`, a compiled
      regex, is not None, `extract_files` writes only the entries with a path that contains a
      match for it.
    """
    count = 0
    for path, size, offset in entries:
        if pattern and not pattern.search(path):
            continue
        parts = path.replace("\\", "/").split("/")
        target_path = output_dir.joinpath(*parts)
        target_path.parent.mkdir(parents=True, exist_ok=True)
        target_path.write_bytes(archive.read_entry_data(size, offset))
        count += 1
    print(f"extracted {count} files to {output_dir}")


def main(argv):
    """`main` runs the command in `argv`, as the module docstring describes."""

    # Read the archive directory.
    command = argv[1]
    path = argv[2]
    archive = Archive(path)
    entries = list(archive.list_entries())

    # Run the command.
    if command == "list":
        print_listing(archive, entries)
    elif command == "extract":
        output_dir = Path(argv[3])
        pattern = None
        if len(argv) > 4:
            pattern = re.compile(argv[4], re.I)
        extract_files(archive, entries, output_dir, pattern)


if __name__ == "__main__":
    main(sys.argv)
