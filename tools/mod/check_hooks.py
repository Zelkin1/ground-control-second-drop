"""This tool checks the function hooks of the mod against gc.exe, without running the game.

A hook replaces the first bytes of a game function, its stolen bytes, with a 5-byte jump, and a
trampoline runs those bytes elsewhere (mod/loader/patch.cpp). The headers in mod/game/ give each
hook as a `<name>Address` and `<name>StolenBytes` pair, or in the older snake_case style as a
`<name>_address` and `<name>_stolen_bytes` pair. For each pair, the tool decodes the
game code and reports a stolen byte count that cuts an instruction, falls outside the limits of
patch.cpp, or moves a relative branch: in the trampoline, that branch would reach a wrong target.
It also reports two hooks whose stolen bytes overlap, because the second one would copy the jump of
the first into its trampoline. It also compares the gc.exe timestamp with `gc::exeTimestamp`. The
addresses would be wrong for another build.

Usage:
  python -I tools/mod/check_hooks.py

The tool reads gc.exe from the path that gcdis.py uses, and exits with 1 when a check fails.
"""
import importlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]  # repository root
# gcdis.py reads gc.exe and holds the disassembler. It is imported once its folder is on the path,
# and puts tools/common, the folder of the PE readers in binary_files.py, on the path too.
sys.path.insert(0, str(ROOT / "tools" / "decompilation"))
gcdis = importlib.import_module("gcdis")
binary_files = importlib.import_module("binary_files")

GAME_HEADER_DIR = ROOT / "mod" / "game"  # The game headers hold every hook address.
# A line such as "constexpr uintptr_t listUpdateAddress = 0x467460;" gives the name
# "listUpdate". A `//` comment after the value is allowed.
HOOK_DEFINE_PATTERN = re.compile(
    r"^constexpr \w+ (\w+?)(_address|Address|_stolen_bytes|StolenBytes) = (0x[0-9a-fA-F]+|\d+);"
    r"\s*(?://.*)?$", re.MULTILINE)
TIMESTAMP_PATTERN = re.compile(r"^constexpr \w+ exe_?[tT]imestamp = (0x[0-9a-fA-F]+);", re.MULTILINE)
# patch.cpp writes a `jmp rel32` of 5 bytes, and its trampoline holds at most 16 stolen bytes.
JUMP_SIZE = 5
MAX_STOLEN_BYTES = 16
# PE format: the link timestamp is 8 bytes into the NT header, after the signature and the
# machine and section count fields.
PE_TIMESTAMP_OFFSET = 8
# Branches with an offset from the next instruction. The "j" prefix of `is_relative_branch` also
# covers the conditional jumps.
RELATIVE_BRANCH_MNEMONICS = ("call", "jmp", "loop", "loope", "loopne", "jecxz", "jcxz")


def read_game_headers():
    """`read_game_headers` returns the text of all headers in mod/game/, joined in name order."""
    texts = [header.read_text(encoding="utf-8") for header in sorted(GAME_HEADER_DIR.glob("*.h"))]
    return "\n".join(texts)


def read_hooks(text):
    """`read_hooks` pairs the address and stolen byte count constants of `text` by name.

    Returns the hooks as (name, address, stolen byte count), sorted by name, and the names of the
    stolen byte counts without an address. Addresses without a count are not hooks and are skipped.
    """
    addresses = {}
    stolen_counts = {}
    for name, kind, value in HOOK_DEFINE_PATTERN.findall(text):
        if kind in ("_address", "Address"):
            addresses[name] = int(value, 0)
        else:
            stolen_counts[name] = int(value, 0)
    hooks = []
    names = []
    for name, stolen_count in sorted(stolen_counts.items()):
        if name in addresses:
            hooks.append((name, addresses[name], stolen_count))
        else:
            names.append(name)
    return hooks, names


def read_exe_timestamp(image):
    """`read_exe_timestamp` returns the link timestamp in the PE header of gc.exe."""
    layout = binary_files.read_pe_layout(image.file_bytes)
    return binary_files.read_u32(image.file_bytes, layout.nt_header_offset + PE_TIMESTAMP_OFFSET)


def is_relative_branch(instruction):
    """`is_relative_branch` tells whether `instruction` is a branch to a target address.

    Capstone shows that target as a hex number. A branch through a register or memory operand has
    no offset to fix, and stays valid in the trampoline.
    """
    mnemonic = instruction.mnemonic
    is_branch = mnemonic in RELATIVE_BRANCH_MNEMONICS or mnemonic.startswith("j")
    return is_branch and instruction.op_str.startswith("0x")


def check_hook(image, address, stolen_count):
    """`check_hook` decodes the `stolen_count` bytes at `address`, and lists the problems found.

    Returns the problems as text lines, and the listing of the decoded instructions.
    """

    # With fewer stolen bytes than the jump, the jump would overwrite code that the trampoline does
    # not run. With more than the limit, the stolen bytes would not fit in the trampoline.
    problems = []
    if not JUMP_SIZE <= stolen_count <= MAX_STOLEN_BYTES:
        problems.append(f"{stolen_count} stolen bytes, outside {JUMP_SIZE} to {MAX_STOLEN_BYTES}")

    # The bytes read past the stolen ones let the last instruction decode in full, even when it
    # ends after them. Capstone stops at the first byte that is not a valid instruction.
    code = image.read(address, stolen_count + gcdis.MAX_INSTRUCTION_BYTES)
    decoded_count = 0
    listing = []
    for instruction in image.disassembler.disasm(code, address):
        if decoded_count >= stolen_count:
            break
        decoded_count += instruction.size
        listing.append(f"{instruction.address:#x}: {instruction.mnemonic} {instruction.op_str}")
        if is_relative_branch(instruction):
            problems.append(f"relative branch in the stolen bytes: {listing[-1]}")

    # The jump back from the trampoline lands right after the stolen bytes. If they ended inside
    # an instruction, the game would run the rest of it as code.
    if decoded_count < stolen_count:
        problems.append(f"only {decoded_count} of {stolen_count} bytes decode")
    elif decoded_count > stolen_count:
        problems.append(f"{stolen_count} stolen bytes end inside an instruction "
                        f"(instructions end at {decoded_count})")
    return problems, listing


def find_overlaps(hooks):
    """`find_overlaps` returns a text line for each pair of `hooks` whose stolen bytes overlap."""
    problems = []
    end = 0
    for name, address, stolen_count in sorted(hooks, key=lambda hook: hook[1]):
        if address < end:
            problems.append(f"{name} ({address:#x}) overlaps the stolen bytes of {previous_name}, "
                            f"which end at {end:#x}")
        if address + stolen_count > end:
            end = address + stolen_count
            previous_name = name
    return problems


def main():
    """`main` runs all checks, prints each failure, and returns the exit status."""
    text = read_game_headers()
    image = gcdis.Image()
    is_valid = True

    # The game build must be the one that the addresses were found in.
    timestamp_match = TIMESTAMP_PATTERN.search(text)
    expected_timestamp = int(timestamp_match.group(1), 0)
    timestamp = read_exe_timestamp(image)
    if timestamp != expected_timestamp:
        print(f"gc.exe timestamp {timestamp:#010x}, expected {expected_timestamp:#010x}")
        is_valid = False

    # Each failing hook prints its problems, then its decoded instructions.
    hooks, names = read_hooks(text)
    for name in names:
        print(f"{name}: a stolen byte count without an address")
        is_valid = False
    for name, address, stolen_count in hooks:
        problems, listing = check_hook(image, address, stolen_count)
        if not problems:
            continue
        is_valid = False
        print(f"{name} ({address:#x}, {stolen_count} bytes):")
        for problem in problems:
            print(f"  {problem}")
        for line in listing:
            print(f"    {line}")

    for problem in find_overlaps(hooks):
        print(problem)
        is_valid = False

    result = "all hooks pass" if is_valid else "some hooks fail"
    print(f"{len(hooks)} hooks checked against {gcdis.EXE_PATH}: {result}")
    return 0 if is_valid else 1


if __name__ == "__main__":
    sys.exit(main())
