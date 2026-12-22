# list_module_state.py lists, in the C++ sources, the helpers that read or write a private
# variable of their file, and the declarations out of order. Only the entry points of a module
# (public functions, hooks, callbacks, accessors, and frame steps) touch its private state. A
# declaration block holds its constants first, then its types and tables, then its struct
# instances, in a block of their own, then its other variables, and its data pointers last. It
# reads the same sources as check_duplicates.py, with its parser, and checks the `.cpp` files
# only: the shared headers keep each function type after the address of its function.

import dataclasses
import pathlib
import re
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402

FRAME_STEP_WORDS = "frame step"         # words in the overview of a frame step
# Declaration kinds in their order in a block, as indexes in `KIND_NAMES`.
CONSTANT_KIND = 0
TYPE_KIND = 1
INSTANCE_KIND = 2
OTHER_KIND = 3
POINTER_KIND = 4
# Names of the declaration kinds in the report.
KIND_NAMES = ["constant", "type or table", "struct instance", "variable", "data pointer"]
# A struct definition, as in `struct Pool {` or `struct cache::Entry {`, with the struct name.
STRUCT_DEFINITION = re.compile(r"\bstruct\s+(?:\w+::)*(\w+)\s*\{")
# Words in a function declaration that mark a function that another program calls.
ENTRY_MARKERS = {"WINAPI", "CALLBACK", "APIENTRY", "__stdcall", "__cdecl", "__fastcall",
                 "__thiscall", "__declspec"}
# First words of the namespace-scope statements that declare a type, and of those left out.
TYPE_STARTS = {"struct", "enum", "union", "using", "typedef"}
IGNORED_STARTS = {"namespace", "template", "static_assert", "class", "extern", "friend"}
NAME_ENDS = {"=", "[", "{"}             # tokens that end the declared name of a variable
# Tokens around a name that declare it, as in `int count = 0` or `const Grid &grid,`. The pointer
# and reference marks declare only after a type, unlike the `&` of `= &cells[0]`.
POINTER_MARKS = {"*", "&", "&&"}
DECLARATION_FOLLOWERS = {",", ")", "=", ";", "[", "{", ":"}
NOT_TYPE_WORDS = {"return", "case", "else", "delete", "new", "throw", "goto", "sizeof"}
# Tokens before a type at a declaration start, and tokens that cannot be inside template arguments.
TYPE_STARTERS = {";", "{", "}", "(", ",", "const", "constexpr", "constinit", "static",
                 "thread_local", "volatile", "unsigned", "signed", "long", "struct"}
TEMPLATE_STOPS = {";", "{", "}", "(", ")", "=", "&&", "||", "?"}


# One declaration at namespace scope.
@dataclasses.dataclass
class Declaration:
    name: str                           # without its namespace
    line: int                           # line of its name
    first_line: int                     # first and final lines of its statement
    last_line: int
    kind: int                           # index in `KIND_NAMES`
    value_names: set = dataclasses.field(default_factory=set)       # names in its initializer
    block: int = 0                      # block index: braces and functions before it
    is_private: bool = False            # in an anonymous namespace, or `static`
    is_mutable: bool = False            # a variable, also a table with values, not a constant


# One function definition at namespace scope.
@dataclasses.dataclass
class Function:
    name: str                           # qualified as in its definition
    line: int
    is_entry: bool                      # public, marked, `extern "C"`, accessor, or frame step
    start: int                          # token index of its declaration start
    end: int                            # token index of its closing brace
    qualified_name: str = ""            # with the named namespaces open around its definition


# `read_declaration` returns the constant, type, table, or variable declared by the namespace-scope
# `statement`, given without its `;`, or `None` for a function or another declaration.
def read_declaration(statement, struct_names):
    texts = [text for text, _ in statement]
    if not texts or texts[0] in IGNORED_STARTS:
        return None
    first_line = statement[0][1]
    last_line = statement[-1][1]
    if texts[0] in TYPE_STARTS:
        name = next((text for text in texts[1:] if text != "class"), "")
        return Declaration(name=name, line=first_line, first_line=first_line,
                           last_line=last_line, kind=TYPE_KIND)

    end = len(texts)
    for i, text in enumerate(texts):
        if text == "(":
            return None
        if text in NAME_ENDS:
            end = i
            break
    name_index = end - 1
    if name_index < 1 or not check_duplicates.is_name(texts[name_index]):
        return None
    _, start = check_duplicates.read_qualified_name(statement, name_index)
    type_texts = texts[:start]
    if not type_texts:
        return None

    # An array that starts with values is a table, unlike one that starts empty (`= {}`), and
    # unlike the characters of one string.
    is_pointer_type = "*" in type_texts
    is_string = "char" in type_texts and not is_pointer_type
    is_array = (end < len(texts) and texts[end] == "[") or "array" in type_texts
    is_array = is_array and not is_string
    value_start = texts.index("=") + 1 if "=" in texts else len(texts)
    has_values = value_start < len(texts) and texts[value_start:value_start + 2] != ["{", "}"]
    is_const = type_texts[-1] == "const" or ("const" in type_texts and not is_pointer_type)
    value_names = {text for text in texts[value_start:] if check_duplicates.is_name(text)}

    # A constant of a struct type is built from that struct, like a table.
    is_constant = "constexpr" in type_texts or is_const
    if is_constant:
        is_built = is_array or type_texts[-1] in struct_names
        kind = TYPE_KIND if is_built else CONSTANT_KIND
    elif is_array:
        kind = TYPE_KIND if has_values else OTHER_KIND
    elif type_texts[-1] == "*":
        kind = POINTER_KIND
    elif type_texts[-1] in struct_names:
        kind = INSTANCE_KIND
    else:
        kind = OTHER_KIND
    return Declaration(name=texts[name_index], line=statement[name_index][1],
                       first_line=first_line, last_line=last_line, kind=kind,
                       value_names=value_names, is_mutable=not is_constant)


# `is_accessor` tells whether the function `name`, with the header tokens `header`, gets module
# state: its name starts with `get` and it returns a pointer, a reference, or a handle.
def is_accessor(name, header):
    base_name = name.split("::")[-1]
    return_type = header[:header.index("(")]
    returns_pointer_like = bool({"*", "&", "HANDLE"} & set(return_type))
    return base_name.startswith("get") and returns_pointer_like


# `is_frame_step` tells whether the comment lines of `lines` right above the line `first_line`,
# counted from 1, name the function that starts there a frame step.
def is_frame_step(lines, first_line):
    index = first_line - 2
    while index >= 0 and lines[index].lstrip().startswith("//"):
        if FRAME_STEP_WORDS in lines[index]:
            return True
        index -= 1
    return False


# `scan_file` returns the declarations and function definitions at namespace scope in `tokens`,
# with the struct types `struct_names` and the source `lines` that hold the overviews.
def scan_file(tokens, struct_names, lines):
    declarations = []
    functions = []
    open_kinds = []                     # per open namespace: "anonymous", "extern", or "named"
    open_names = []                     # per open namespace: its name, `None` or "" if unnamed
    block = 0
    statement_start = 0
    i = 0
    while i < len(tokens):
        text = tokens[i][0]
        if text == "}":
            if open_kinds:
                open_kinds.pop()
                open_names.pop()
            block += 1
            statement_start = i + 1
        elif text == ";":
            statement = tokens[statement_start:i]
            declaration = read_declaration(statement, struct_names)
            if declaration:
                is_static = any(word == "static" for word, _ in statement)
                declaration.block = block
                declaration.is_private = "anonymous" in open_kinds or is_static
                declarations.append(declaration)
            statement_start = i + 1
        elif text == "{":
            name = check_duplicates.find_function_name(tokens, i)
            end = check_duplicates.find_closing_brace(tokens, i)
            if name:
                header = [word for word, _ in tokens[statement_start:i]]
                is_local = "anonymous" in open_kinds or "static" in header
                is_marked = bool(set(header) & ENTRY_MARKERS) or "extern" in open_kinds
                is_step = is_frame_step(lines, tokens[statement_start][1])
                is_entry = not is_local or is_marked or is_step or is_accessor(name, header)
                namespaces = [open_name for open_name in open_names if open_name]
                qualified_name = name if "::" in name else "::".join([*namespaces, name])
                functions.append(Function(name=name, line=tokens[i][1], is_entry=is_entry,
                                          start=statement_start, end=end,
                                          qualified_name=qualified_name))
                block += 1
                statement_start = end + 1
                i = end
            elif check_duplicates.opens_namespace(tokens, i):
                namespace = check_duplicates.read_namespace_name(tokens, i)
                kinds = {None: "anonymous", "": "extern"}
                open_kinds.append(kinds.get(namespace, "named"))
                open_names.append(namespace)
                block += 1
                statement_start = i + 1
            else:
                i = end                 # a type body or an initializer stays in the statement
        i += 1
    return declarations, functions


# `mark_pointer_uses` marks as entries the `functions` whose name `tokens` hold outside a call,
# such as a hook passed to its installer or a callback passed to a sort.
def mark_pointer_uses(tokens, functions):
    by_name = {function.name: function for function in functions if not function.is_entry}
    for i, (text, _) in enumerate(tokens):
        function = by_name.get(text)
        if not function:
            continue
        previous = tokens[i - 1][0] if i > 0 else ""
        if previous in (".", "->"):
            continue
        if check_duplicates.find_following_token(tokens, i) != "(":
            function.is_entry = True


# `closes_template` tells whether the `>` at `index` of `tokens` closes the template arguments of
# a type, as in `std::array<int, 3>`, and not a comparison such as `if (i > count)`.
def closes_template(tokens, index):
    depth = 0
    for i in range(index, 0, -1):
        text = tokens[i][0]
        if text in TEMPLATE_STOPS:
            return False
        depth += {">": 1, "<": -1}.get(text, 0)
        if depth == 0:
            return check_duplicates.is_name(tokens[i - 1][0])
    return False


# `starts_declaration` tells whether the type name that ends at `index` of `tokens` starts a
# declaration: at the statement start, after an opening bracket or a comma, or after a qualifier.
def starts_declaration(tokens, index):
    while index >= 2 and tokens[index - 1][0] == "::":
        index -= 2
    return index == 0 or tokens[index - 1][0] in TYPE_STARTERS


# `is_declared` tells whether `tokens` declare `name` as a parameter or a local variable.
def is_declared(tokens, name):
    for i in range(1, len(tokens) - 1):
        if tokens[i][0] != name or tokens[i + 1][0] not in DECLARATION_FOLLOWERS:
            continue

        # A pointer mark follows a type only at a declaration start, unlike `return x * scale;`.
        previous_index = i - 1
        while previous_index > 0 and tokens[previous_index][0] in POINTER_MARKS:
            previous_index -= 1
        previous = tokens[previous_index][0]
        has_marks = previous_index < i - 1
        if previous == ">":
            if closes_template(tokens, previous_index):
                return True
            continue
        is_type_word = check_duplicates.is_name(previous) and previous not in NOT_TYPE_WORDS
        if is_type_word and (not has_marks or starts_declaration(tokens, previous_index)):
            return True
    return False


# `find_used_variables` returns the `names` of variables or functions used by the function
# `tokens` and not declared again in them.
def find_used_variables(tokens, names):
    used = set()
    for i, (text, _) in enumerate(tokens):
        previous = tokens[i - 1][0] if i > 0 else ""
        if text in names and previous not in (".", "->"):
            used.add(text)
    return sorted(name for name in used if not is_declared(tokens, name))


# `find_misplaced_declarations` returns `(declaration, reason)` pairs for the `declarations` out of
# kind order in their block, and for struct instances with no blank line before a variable.
def find_misplaced_declarations(declarations, lines):
    misplaced = []
    latest_kinds = {}                   # per block: latest kind in `KIND_NAMES` order so far
    for i, declaration in enumerate(declarations):
        latest = latest_kinds.get(declaration.block, CONSTANT_KIND)

        # A declaration whose initializer names one of a later kind may follow it, as the entry
        # count of a table or an instance that points into an array do.
        later_names = {earlier.name for earlier in declarations[:i]
                       if earlier.block == declaration.block and earlier.kind > declaration.kind}
        is_derived = bool(declaration.value_names & later_names)
        if declaration.kind < latest and not is_derived:
            reason = f"{KIND_NAMES[declaration.kind]} after a {KIND_NAMES[latest]}"
            misplaced.append((declaration, reason))
        latest_kinds[declaration.block] = max(latest, declaration.kind)

        # A blank line must end the block of struct instances before the next variable.
        following = declarations[i + 1] if i + 1 < len(declarations) else None
        if declaration.kind != INSTANCE_KIND or not following:
            continue
        if following.block != declaration.block or following.kind <= INSTANCE_KIND:
            continue
        between = lines[declaration.last_line:following.first_line - 1]
        if not any(line.strip() == "" for line in between):
            misplaced.append((declaration, f"struct instance joined to `{following.name}`"))
    return misplaced


# `scan_sources` returns, for each C++ source of `paths`, its lines, its tokens, its declarations,
# and its functions with their entry marks. The struct names of all sources mark the instances.
def scan_sources(paths):
    sources = set(check_duplicates.list_sources()) | set(paths)
    texts = {source: source.read_text(encoding="utf-8", errors="replace") for source in sources}
    codes = {source: check_duplicates.strip_code(text) for source, text in texts.items()}
    struct_names = set()
    for code in codes.values():
        struct_names.update(STRUCT_DEFINITION.findall(code))

    scans = {}
    for path in paths:
        lines = texts[path].splitlines()
        tokens = check_duplicates.tokenize(codes[path])
        declarations, functions = scan_file(tokens, struct_names, lines)
        mark_pointer_uses(tokens, functions)
        scans[path] = (lines, tokens, declarations, functions)
    return scans


def main():
    sources = [source for source in check_duplicates.list_sources() if source.suffix == ".cpp"]
    helper_rows = []
    order_rows = []
    for source, (lines, tokens, declarations, functions) in scan_sources(sources).items():
        path = source.relative_to(check_duplicates.ROOT).as_posix()
        private_names = {declaration.name for declaration in declarations
                         if declaration.is_mutable and declaration.is_private}
        for function in functions:
            if function.is_entry:
                continue
            function_tokens = tokens[function.start:function.end + 1]
            used = find_used_variables(function_tokens, private_names)
            if used:
                helper_rows.append(f"{path}:{function.line} {function.name}: {', '.join(used)}")

        for declaration, reason in find_misplaced_declarations(declarations, lines):
            order_rows.append(f"{path}:{declaration.line} {declaration.name}: {reason}")

    sections = [
        ("helpers that read or write private variables of their file", helper_rows),
        ("declarations out of order", order_rows),
    ]
    for title, rows in sections:
        print(f"=== {title}: {len(rows)}")
        for row in rows:
            print(row)


if __name__ == "__main__":
    main()
