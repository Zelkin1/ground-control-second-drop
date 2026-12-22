# check_duplicates.py looks for copies in the C++ sources and headers of the mod, simulator, and
# tools/mod folders: functions with similar token sequences or that use the same outside
# names, constants with the same name in several files, and constants with the same distinctive
# value. It fails on each match that tools/accepted_duplicates.txt does not accept, and on each
# entry of that list that names no function or constant of the sources. The exit status is 1 when
# the check fails and 2 for wrong arguments.

import dataclasses
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
ACCEPTED_FILE = ROOT / "tools" / "accepted_duplicates.txt"
SOURCE_SUFFIXES = {".cpp", ".h"}
SOURCE_ROOTS = [ROOT / "mod", ROOT / "simulator" / "src", ROOT / "tools" / "mod"]
# Shorter functions, such as one call or one field read, match many others by their shape alone.
MIN_FUNCTION_TOKENS = 20
SHINGLE_TOKENS = 6                      # length of the token sequences that two bodies share
MIN_SEQUENCE_SIMILARITY = 0.5           # shared sequences over all sequences of both bodies
# Two bodies that use the same outside names, such as calls and fields, can be rewritten copies.
MIN_TOUCHED_NAMES = 4                   # fewer names, such as one vector call, match by chance
MIN_TOUCHED_SIMILARITY = 0.7            # shared names over all names of both bodies
# Smaller constant values, such as field offsets, repeat by chance.
MIN_DISTINCTIVE_DIGITS = 4              # significant digits of a distinctive decimal value
MAX_PLAIN_HEX = 0xFFFF                  # largest hex value that is not distinctive

# Literals become `""` and `''` in `strip_code`, so that a token never starts inside one.
TOKEN_PATTERN = re.compile(r'0[xX][0-9a-fA-F]+[uUlL]*'
                           r'|\d+\.?\d*(?:[eE][-+]?\d+)?[fFuUlL]*'
                           r'|\.\d+(?:[eE][-+]?\d+)?[fF]?'
                           r'|[A-Za-z_]\w*'
                           r'|""|\'\'|::|->|<<|>>|<=|>=|==|!=|&&|\|\||\+\+|--|[-+*/%&|^]='
                           r'|\S')
# A number as the preprocessor reads it, with its suffix and digit separators, such as `0x1'FFu`.
PP_NUMBER_PATTERN = re.compile(r"\d(?:[eEpP][-+]|['\w.])*")
NUMBER_PATTERN = re.compile(r'[-+]?(0[xX][0-9a-fA-F]+|\d+\.?\d*(?:[eE][-+]?\d+)?'
                            r'|\.\d+(?:[eE][-+]?\d+)?)[fFuUlL]*')
# The type of a constant has one word or more, each with its template arguments, such as
# `long double` or `std::array<float, 3>`. The value is a braced list, such as a table or a GUID,
# or an expression.
CONSTANT_PATTERN = re.compile(r'\bconstexpr\s+(?:const\s+)?'
                              r'(?:[\w:]+(?:<[^;={}]*>)?(?:\s*\*\s*|\s+))+(\w+)\s*'
                              r'(?:\[[^\]]*\])?\s*=\s*(\{.*?\}|[^;{}]+);', re.DOTALL)
# Words that stay in the token sequence of a body, so that its control flow and types count.
KEPT_WORDS = {"auto", "bool", "break", "case", "char", "const", "constexpr", "continue", "do",
              "double", "else", "false", "float", "for", "if", "int", "int32_t", "long",
              "nullptr", "reinterpret_cast", "return", "sizeof", "static", "static_cast",
              "struct", "switch", "true", "uint16_t", "uint32_t", "uint8_t", "unsigned", "void",
              "while"}
# A name before a parenthesis that cannot be the name of a function definition.
NOT_FUNCTION_NAMES = {"alignof", "catch", "decltype", "for", "if", "return", "sizeof",
                      "static_assert", "switch", "while"}
# Words between the parameter list of a function definition and its body.
FUNCTION_QUALIFIERS = {"const", "final", "noexcept", "override"}


# One function definition or constant definition. `key` names it in the accepted list.
@dataclasses.dataclass
class Definition:
    path: str                           # path from the project root, with `/`
    name: str                           # qualified as written, such as `fog::installHook`
    line: int                           # line of the function's opening brace or of `constexpr`
    normalized_tokens: list = dataclasses.field(default_factory=list)  # of a function body
    touched_names: set = dataclasses.field(default_factory=set)  # outside names that the body uses
    value: object = None                # comparable value of a distinctive constant, else `None`

    @property
    def key(self):
        return (self.path, self.name)


# `list_sources` lists the C++ sources and headers under `source_roots`, sorted by path within
# each folder.
def list_sources(source_roots=SOURCE_ROOTS):
    sources = []
    for source_root in source_roots:
        paths = sorted(source_root.rglob("*"))
        sources.extend(path for path in paths
                       if path.suffix in SOURCE_SUFFIXES and path.is_file())
    return sources


# `strip_code` removes the comments, preprocessor lines, and digit separators of `text`, and
# empties its literals. It keeps every line break, so that offsets still give the line numbers.
def strip_code(text):
    parts = []
    i = 0
    is_line_start = True
    while i < len(text):
        char = text[i]

        # A preprocessor line runs to the next line break that no backslash continues.
        if is_line_start and char == "#":
            end = i
            while True:
                end = text.find("\n", end)
                if end < 0 or text[end - 1] != "\\":
                    break
                parts.append("\n")
                end += 1
            i = len(text) if end < 0 else end
            continue
        if text.startswith("//", i):
            end = text.find("\n", i)
            i = len(text) if end < 0 else end
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = len(text) if end < 0 else end + 2
            parts.append("\n" * text.count("\n", i, end))
            i = end
            continue

        # A number can hold digit separators, such as `1'000`, which start no character literal.
        if char.isdigit() and not re.match(r"\w", text[i - 1:i]):
            number = PP_NUMBER_PATTERN.match(text, i).group()
            parts.append(number.replace("'", ""))
            is_line_start = False
            i += len(number)
            continue
        if char in "\"'":
            end = i + 1
            while end < len(text) and text[end] != char:
                end += 2 if text[end] == "\\" else 1
            parts.append(char * 2)
            i = end + 1
            continue
        parts.append(char)
        if char == "\n":
            is_line_start = True
        elif not char.isspace():
            is_line_start = False
        i += 1
    return "".join(parts)


# `tokenize` splits the stripped `code` into tokens, each a pair of its text and its line number.
def tokenize(code):
    tokens = []
    line = 1
    position = 0
    for match in TOKEN_PATTERN.finditer(code):
        line += code.count("\n", position, match.start())
        position = match.start()
        tokens.append((match.group(), line))
    return tokens


# `is_name` tells whether the token text `text` is an identifier.
def is_name(text):
    return re.fullmatch(r"[A-Za-z_]\w*", text) is not None


# `read_qualified_name` returns the name that ends at token `index`, with the namespaces and
# types before it (`fog::installHook`), and the index of its first token.
def read_qualified_name(tokens, index):
    name = tokens[index][0]
    while index >= 2 and tokens[index - 1][0] == "::" and is_name(tokens[index - 2][0]):
        index -= 2
        name = tokens[index][0] + "::" + name
    return name, index


# `opens_namespace` tells whether the brace at token `index` opens a namespace or an
# `extern "C"` block, whose content stays at namespace scope.
def opens_namespace(tokens, index):
    previous = tokens[index - 1][0] if index > 0 else ""
    if previous == "namespace":
        return True
    if previous == '""':
        return index >= 2 and tokens[index - 2][0] == "extern"
    if not is_name(previous):
        return False
    _, start = read_qualified_name(tokens, index - 1)
    return start > 0 and tokens[start - 1][0] == "namespace"


# `read_namespace_name` returns the name of the namespace that the brace at token `index` opens:
# `None` for an anonymous namespace, and "" for an `extern "C"` block.
def read_namespace_name(tokens, index):
    previous = tokens[index - 1][0]
    if previous == "namespace":
        return None
    if previous == '""':
        return ""
    name, _ = read_qualified_name(tokens, index - 1)
    return name


# `find_following_token` returns the text of the token after the name at token `index`, past a
# template argument list such as `<void *>`, or "" at the end of `tokens`.
def find_following_token(tokens, index):
    i = index + 1
    if i < len(tokens) and tokens[i][0] == "<":
        depth = 0
        while i < len(tokens):
            depth += {"<": 1, ">": -1, ">>": -2}.get(tokens[i][0], 0)
            if depth <= 0:
                break
            i += 1

        i += 1
    return tokens[i][0] if i < len(tokens) else ""


# `find_function_name` returns the name of the function whose body the brace at token `index`
# opens, or `None` when the brace opens something else, such as a struct or an initializer.
def find_function_name(tokens, index):
    end = index - 1
    while end >= 0 and tokens[end][0] in FUNCTION_QUALIFIERS:
        end -= 1
    if end < 0 or tokens[end][0] != ")":
        return None

    # The parameter list starts at the matching parenthesis, after the function name.
    depth = 0
    start = end
    while start >= 0:
        depth += {")": 1, "(": -1}.get(tokens[start][0], 0)
        if depth == 0:
            break
        start -= 1
    if start < 1:
        return None

    previous = tokens[start - 1][0]
    if start >= 2 and tokens[start - 2][0] == "operator":
        return "operator" + previous
    if not is_name(previous) or previous in NOT_FUNCTION_NAMES:
        return None
    name, _ = read_qualified_name(tokens, start - 1)
    return name


# `find_closing_brace` returns the index of the brace that closes the one at token `index`.
def find_closing_brace(tokens, index):
    depth = 0
    for i in range(index, len(tokens)):
        depth += {"{": 1, "}": -1}.get(tokens[i][0], 0)
        if depth == 0:
            return i
    return len(tokens) - 1


# `normalize_body` replaces the names outside `KEPT_WORDS` and the numbers of the body `tokens`
# with `ID` and `NUM`, so that a copy with other names and values gives the same sequence.
def normalize_body(tokens):
    normalized = []
    for text, _ in tokens:
        if is_name(text):
            normalized.append(text if text in KEPT_WORDS else "ID")
        elif text[0].isdigit() or (text[0] == "." and len(text) > 1):
            normalized.append("NUM")
        else:
            normalized.append(text)
    return normalized


# `collect_touched_names` returns the names that the body `tokens` takes from outside the
# function: called functions, qualified names, constants, types, and fields as `.name`. The
# `constant_names` of all sources tell the constants from the variables, which share their case.
def collect_touched_names(tokens, constant_names):
    texts = [text for text, _ in tokens]
    names = set()
    i = 0
    while i < len(texts):
        if not is_name(texts[i]) or texts[i] in KEPT_WORDS:
            i += 1
            continue

        # A qualified name, such as `gc::readFloat`, counts as one name.
        start = i
        while i + 2 < len(texts) and texts[i + 1] == "::" and is_name(texts[i + 2]):
            i += 2
        name = "".join(texts[start:i + 1])

        # Names of the variable styles, `camelCase`, `snake_case`, and `p_PascalCase` pointers, stay
        # out unless they are called or name a constant; so does a function passed by pointer.
        previous = texts[start - 1] if start > 0 else ""
        following = texts[i + 1] if i + 1 < len(texts) else ""
        is_variable_style = name[0].islower() and name not in constant_names
        if previous in (".", "->"):
            names.add("." + name)
        elif "::" in name or following == "(" or not is_variable_style:
            names.add(name)
        i += 1
    return names


# `find_functions` returns the function definitions at namespace scope in the `tokens` of the
# file at `path`. The code style puts no function inside a struct.
def find_functions(path, tokens, constant_names):
    functions = []
    is_namespace_scope = []             # one entry per open brace: True for a namespace brace
    i = 0
    while i < len(tokens):
        text = tokens[i][0]
        if text == "}":
            if is_namespace_scope:
                is_namespace_scope.pop()
        elif text == "{":
            name = None
            if all(is_namespace_scope):
                name = find_function_name(tokens, i)
            if name:
                end = find_closing_brace(tokens, i)
                body = tokens[i + 1:end]
                normalized_tokens = normalize_body(body)
                touched_names = collect_touched_names(body, constant_names)
                functions.append(Definition(path=path, name=name, line=tokens[i][1],
                                            normalized_tokens=normalized_tokens,
                                            touched_names=touched_names))
                i = end
            else:
                is_namespace_scope.append(opens_namespace(tokens, i))
        i += 1
    return functions


# `read_constant_value` returns a comparable form of the constant value `text` when the value
# is distinctive, and `None` when other constants could have it by chance.
def read_constant_value(text):
    text = " ".join(text.split())

    # A braced list, such as a GUID, is distinctive when one of its numbers is.
    if text.startswith("{"):
        numbers = re.findall(r"(?<![\w.])(?:0[xX][0-9a-fA-F]+[uUlL]*|\d+\.?\d*[fFuUlL]*)", text)
        if any(read_constant_value(number) is not None for number in numbers):
            return "".join(text.split())
        return None

    # An expression that names other constants is distinctive; `true` or a plain sum is not.
    if not NUMBER_PATTERN.fullmatch(text):
        names = set(re.findall(r"(?<![\w.])[A-Za-z_]\w*", text)) - {"true", "false", "nullptr"}
        return text if names else None

    sign = -1 if text.startswith("-") else 1
    literal = text.lstrip("+-")
    if literal[:2] in ("0x", "0X"):
        number = int(literal.rstrip("uUlL"), 16)
        return sign * number if number > MAX_PLAIN_HEX else None

    # Powers of two, such as buffer sizes, repeat by chance. TODO: confirm
    literal = literal.rstrip("fFuUlL")
    number = float(literal)
    if number.is_integer() and number > 0 and int(number).bit_count() == 1:
        return None

    # Significant digits are those left without the exponent, the point, and the outer zeros.
    digits = re.split(r"[eE]", literal)[0].replace(".", "").strip("0")
    if len(digits) < MIN_DISTINCTIVE_DIGITS:
        return None
    number = int(number) if number.is_integer() else number
    return sign * number


# `find_constants` returns the `constexpr` constants in the stripped `code` of the file at
# `path`, with their values when they are distinctive.
def find_constants(path, code):
    constants = []
    for match in CONSTANT_PATTERN.finditer(code):
        line = code.count("\n", 0, match.start()) + 1
        value = read_constant_value(match.group(2))
        constants.append(Definition(path=path, name=match.group(1), line=line, value=value))
    return constants


# `read_definitions` returns the function definitions and the constants of all sources.
def read_definitions():
    codes = []
    constants = []
    for source in list_sources():
        path = source.relative_to(ROOT).as_posix()
        code = strip_code(source.read_text(encoding="utf-8", errors="replace"))
        codes.append((path, code))
        constants.extend(find_constants(path, code))

    # The constants of all files come first, because a body can use those of another file.
    constant_names = {constant.name for constant in constants}
    functions = []
    for path, code in codes:
        functions.extend(find_functions(path, tokenize(code), constant_names))
    return functions, constants


# `find_similar_sets` returns the pairs of `entries` whose sets share at least `threshold` of their
# items, each pair with `label` and its similarity. Each entry pairs a function with its set.
def find_similar_sets(entries, threshold, label):
    # A set with more than 1 / `threshold` times the items of a smaller one cannot reach the
    # threshold, so that the inner loop over the sets sorted by size stops at the first such set.
    entries = sorted(entries, key=lambda entry: len(entry[1]))
    pairs = []
    for i, (function, items) in enumerate(entries):
        for other, other_items in entries[i + 1:]:
            if len(other_items) * threshold > len(items):
                break
            if other.key == function.key:
                continue
            shared = len(items & other_items)
            similarity = shared / (len(items) + len(other_items) - shared)
            if similarity >= threshold:
                pairs.append((function, other, f"{label} ({similarity:.2f})"))
    return pairs


# `find_similar_functions` returns, with their similarity, the function pairs whose bodies
# share at least `MIN_SEQUENCE_SIMILARITY` of token sequences or `MIN_TOUCHED_SIMILARITY` of names.
def find_similar_functions(functions):
    sequence_entries = []
    name_entries = []
    for function in functions:
        tokens = function.normalized_tokens
        if len(tokens) >= MIN_FUNCTION_TOKENS:
            start_count = len(tokens) - SHINGLE_TOKENS + 1
            shingles = {tuple(tokens[i:i + SHINGLE_TOKENS]) for i in range(start_count)}
            sequence_entries.append((function, shingles))
        if len(function.touched_names) >= MIN_TOUCHED_NAMES:
            name_entries.append((function, function.touched_names))

    pairs = find_similar_sets(sequence_entries, MIN_SEQUENCE_SIMILARITY,"similar functions")

    # A pair that both comparisons find is reported once.
    found_pairs = {frozenset((first.key, second.key)) for first, second, _ in pairs}
    name_pairs = find_similar_sets(name_entries, MIN_TOUCHED_SIMILARITY, "same names used")
    for first, second, label in name_pairs:
        if frozenset((first.key, second.key)) not in found_pairs:
            pairs.append((first, second, label))
    return pairs


# `find_constant_matches` returns the pairs of constants with the same name in two files, in any
# letter case, and the pairs with the same distinctive value, each pair with a label.
def find_constant_matches(constants):
    pairs = []
    for i, constant in enumerate(constants):
        for other in constants[i + 1:]:
            if other.name.lower() == constant.name.lower() and other.path != constant.path:
                pairs.append((constant, other, "same constant name"))
            elif other.value is not None and other.value == constant.value:
                if other.key != constant.key:
                    pairs.append((constant, other, f"same constant value {constant.value}"))
    return pairs


# `read_accepted_groups` maps each entry of the accepted list, a pair of a path and a name, to its
# line number and the indexes of the groups that hold it. Each `## ` line starts a group.
def read_accepted_groups():
    entries = {}
    group_index = -1
    lines = ACCEPTED_FILE.read_text(encoding="utf-8").splitlines()
    for line_number, line in enumerate(lines, 1):
        text = line.strip()
        if text.startswith("## "):
            group_index += 1
            continue
        if not text or text.startswith("#"):
            continue
        path, _, name = text.partition(" ")
        line_and_groups = entries.setdefault((path, name.strip()), (line_number, set()))
        line_and_groups[1].add(group_index)
    return entries


# `main` runs the check and prints each match that no accepted group holds, and each entry of the
# accepted list that names nothing. It returns 1 when it prints any, and 2 for wrong arguments.
def main():
    if sys.argv[1:]:
        print("usage: python -I tools/check_duplicates.py")
        return 2

    functions, constants = read_definitions()
    entries = read_accepted_groups()
    problems = []

    # A match is accepted when one group holds both of its definitions.
    pairs = find_similar_functions(functions) + find_constant_matches(constants)
    for first, second, label in pairs:
        first_groups = entries.get(first.key, (0, set()))[1]
        second_groups = entries.get(second.key, (0, set()))[1]
        if not first_groups & second_groups:
            problems.append(f"{label}: {first.path}:{first.line} {first.name} ~ "
                            f"{second.path}:{second.line} {second.name}")

    # An entry for a renamed or deleted definition would accept a later copy with its old name.
    keys = {definition.key for definition in functions + constants}
    for (path, name), (line_number, _) in entries.items():
        if (path, name) not in keys:
            problems.append(f"{ACCEPTED_FILE.name}:{line_number}: no definition {path} {name}")

    for problem in problems:
        print(problem)
    if problems:
        print(f"duplicate check failed: {len(problems)} problems; merge the copies, or add them "
              f"to {ACCEPTED_FILE.relative_to(ROOT).as_posix()} with a reason")
        return 1
    print(f"duplicate check passed: {len(functions)} functions, {len(constants)} constants")
    return 0


if __name__ == "__main__":
    sys.exit(main())
