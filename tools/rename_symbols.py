"""This script renames identifiers by a table of old and new names.

Usage: python -I tools/rename_symbols.py TABLE FILE...

Each `TABLE` line holds an old name, a tab, and the new name. In C and C++ source files, the
script renames the identifiers in code and in preprocessor lines other than `#include`. It keeps
string literals, member names after `.` or `->`, every name inside struct and union bodies, and
locals or parameters that have an old name. Names declared in a namespace body count as file
scope names, not as locals. In comments and in all other files, it renames only the words inside
backticks; otherwise, a prose word that matches an old name would be renamed too. The files are
read and written as bytes, and their line ends stay unchanged.
"""
import re
import sys
from pathlib import Path

# `TOKEN_PATTERN` splits C source into comments, string and character literals, preprocessor
# lines with their backslash continuations, identifiers, white space, and single other characters.
# A white space token is one line end or a run of spaces and tabs. A run across a line end would
# take the indent before a `#`, and the indented preprocessor line would not be found.
TOKEN_PATTERN = re.compile(
    r'(?P<comment>//[^\n]*|/\*.*?\*/)'
    r'|(?P<string>"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\')'
    r'|(?P<preprocessor>^[ \t]*#[^\n]*(?:\\\r?\n[^\n]*)*)'
    r'|(?P<identifier>[A-Za-z_]\w*)'
    r'|(?P<space>[ \t]+|\r?\n)'
    r'|(?P<other>.)',
    re.DOTALL | re.MULTILINE)
BACKTICK_PATTERN = re.compile(r"`([^`\n]+)`")  # A backtick span within one line.
# Keywords that can come before a name and a `;`, `=`, `,`, `[`, or `)` without declaring it, as
# in `return name;`.
NOT_DECLARATION_WORDS = {"return", "else", "case", "goto", "sizeof", "do"}
RECORD_WORDS = {"struct", "union"}  # Keywords that can start a record body.
SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".hpp")  # Files whose code the script renames.
# Tokens that can come before the type of a pointer declaration: a statement end or block edge, a
# qualifier, or a keyword. Before any other token, as in `speed * name;`, the `*` is a product,
# and `name` is not declared.
STATEMENT_START_TOKENS = {";", "{", "}", "const", "static", "struct", "union", "enum", "unsigned",
                          "signed", "volatile", "extern", "register"}
# A name that is not a member name after `.` or `->`.
WORD_PATTERN = re.compile(r"(?<!\.)(?<!->)\b[A-Za-z_]\w*\b")


def read_table(path):
    """`read_table` reads the rename table at `path` into a dict from old to new names."""
    table = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if line.strip():
            old_name, new_name = line.split("\t")
            table[old_name] = new_name
    return table


def rename_words(text, table):
    """`rename_words` renames each table word in `text`, except member names after `.` or `->`."""
    return WORD_PATTERN.sub(lambda word: table.get(word.group(), word.group()), text)


def rename_in_backticks(text, table):
    """`rename_in_backticks` renames each table word inside the backtick spans of `text`."""
    def span(match):
        return "`" + rename_words(match.group(1), table) + "`"
    return BACKTICK_PATTERN.sub(span, text)


def split_line_comment(line):
    """`split_line_comment` splits a preprocessor line into its code and its trailing `//` or `/*`
    comment. A comment marker inside a string or character literal does not count.
    """
    quote = None
    index = 0
    while index < len(line):
        character = line[index]
        if quote:
            if character == "\\":
                index += 1
            elif character == quote:
                quote = None
        elif character in "\"'":
            quote = character
        elif line.startswith("//", index) or line.startswith("/*", index):
            return line[:index], line[index:]
        index += 1
    return line, ""


def tokenize(text):
    """`tokenize` splits C source `text` into `(kind, value)` pairs, with the `TOKEN_PATTERN` group
    names as kinds.
    """
    return [(match.lastgroup, match.group()) for match in TOKEN_PATTERN.finditer(text)]


def find_previous_code(tokens, index):
    """`find_previous_code` returns the index of the last token before `index` that is neither
    white space nor a comment, or -1 when there is none.
    """
    index -= 1
    while index >= 0 and tokens[index][0] in ("space", "comment"):
        index -= 1
    return index


def find_next_code(tokens, index):
    """`find_next_code` returns the index of the first token after `index` that is neither white
    space nor a comment, or `len(tokens)` when there is none.
    """
    index += 1
    while index < len(tokens) and tokens[index][0] in ("space", "comment"):
        index += 1
    return index


def is_declared_name(tokens, index, is_file_scope):
    """`is_declared_name` tells whether the identifier at `index` is declared, as in `int count;`,
    `Unit *units[8]`, or `(float seconds)`. `is_file_scope` is true outside all braces.
    """

    # A declared name ends the declaration or comes before its initializer, its array size, or
    # the next name.
    next_index = find_next_code(tokens, index)
    if next_index >= len(tokens) or tokens[next_index][1] not in ("=", ";", ",", "[", ")"):
        return False

    # A type name comes before the declared name, with any pointer stars between them.
    previous_index = find_previous_code(tokens, index)
    has_star = False
    while previous_index >= 0 and tokens[previous_index][1] == "*":
        has_star = True
        previous_index = find_previous_code(tokens, previous_index)
    if previous_index < 0:
        return False
    kind, value = tokens[previous_index]
    if kind != "identifier" or value in NOT_DECLARATION_WORDS:
        return False
    if not has_star:
        return True

    # With a star, the type must start the declaration. Inside a function body, a `(` or `,`
    # before it starts a call argument, as in `f(speed * name)`.
    before_type_index = find_previous_code(tokens, previous_index)
    if before_type_index < 0:
        return True
    before_type = tokens[before_type_index][1]
    is_parameter = is_file_scope and before_type in ("(", ",")
    return is_parameter or before_type in STATEMENT_START_TOKENS


def rename_code(text, table):
    """`rename_code` renames the table names in C source `text`. Braces and parentheses show the
    struct and union bodies, and the blocks where a local or parameter hides a renamed global.
    """

    # Parse state. `scopes` holds, for each open block, the old names that its locals and
    # parameters hide, and `pending_parameters` the parameter names of a body not yet opened.
    # `block_depth` counts the open braces other than namespace bodies, which hold file scope
    # names.
    tokens = tokenize(text)
    output = []
    brace_depth = 0
    record_depths = []        # brace depths of the open struct and union bodies
    namespace_depths = []        # brace depths of the open namespace bodies
    is_record_pending = False
    is_namespace_pending = False
    scopes = [set()]
    pending_parameters = set()
    paren_depth = 0
    for index, (kind, value) in enumerate(tokens):
        block_depth = brace_depth - len(namespace_depths)
        # Comments, literals, and white space. In comments, only names in backticks are renamed.
        if kind == "comment":
            output.append(rename_in_backticks(value, table))
            continue
        if kind in ("string", "space"):
            output.append(value)
            continue

        # Preprocessor lines. `#include` lines stay unchanged; otherwise, a word in a header
        # file name could be renamed. In other lines, every table word in the code is renamed.
        if kind == "preprocessor":
            if value.lstrip().startswith("#include"):
                output.append(value)
            else:
                code, comment = split_line_comment(value)
                output.append(rename_words(code, table))
                output.append(rename_in_backticks(comment, table))
            continue

        # Punctuation updates the parse state. A `struct` or `union` keyword starts a record
        # body only when `{` is the next punctuation; in `struct Name *pointer;`, the `*` ends it.
        if kind == "other":
            if value != "{":
                is_record_pending = False
            if value == ";":
                is_namespace_pending = False        # a namespace alias has no body
            if value == "{":
                brace_depth += 1
                if is_record_pending:
                    record_depths.append(brace_depth)
                    is_record_pending = False
                if is_namespace_pending:
                    namespace_depths.append(brace_depth)
                    is_namespace_pending = False
                scopes.append(set(pending_parameters))
                pending_parameters = set()
            elif value == "}":
                if record_depths and record_depths[-1] == brace_depth:
                    record_depths.pop()
                if namespace_depths and namespace_depths[-1] == brace_depth:
                    namespace_depths.pop()
                brace_depth -= 1

                # The file scope stays, even after an unmatched `}`.
                if len(scopes) > 1:
                    scopes.pop()
            elif value == "(":
                paren_depth += 1
            elif value == ")":
                # Without the floor at 0, an unmatched `)` would hide the next parameter list.
                paren_depth = max(0, paren_depth - 1)
            elif value == ";" and block_depth == 0:
                # A `;` at file scope ends a prototype; its parameters hide nothing.
                pending_parameters = set()
            output.append(value)
            continue

        # Identifiers. Member names and names in record bodies keep their names; otherwise, a
        # field that shares its name with a renamed global would be renamed too.
        if value in RECORD_WORDS:
            is_record_pending = True
        if value == "namespace":
            is_namespace_pending = True
        previous_index = find_previous_code(tokens, index)
        previous_value = tokens[previous_index][1] if previous_index >= 0 else ""
        is_after_minus = previous_index > 0 and tokens[previous_index - 1][1] == "-"
        is_arrow = previous_value == ">" and is_after_minus
        is_member = previous_value == "." or is_arrow
        is_in_record = bool(record_depths)
        if value not in table or is_member or is_in_record:
            output.append(value)
            continue

        # A local or parameter with an old name hides the renamed global in its block and nested
        # blocks, where it keeps its name; parameter names wait for the function body to open.
        is_file_scope = block_depth == 0
        if is_declared_name(tokens, index, is_file_scope) and (block_depth > 0 or paren_depth > 0):
            if block_depth == 0:
                pending_parameters.add(value)
            else:
                scopes[-1].add(value)
            output.append(value)
            continue
        if any(value in scope for scope in scopes):
            output.append(value)
            continue
        output.append(table[value])
    return "".join(output)


def main():
    """`main` renames the table names in each file named on the command line and prints how many
    files changed.
    """
    if len(sys.argv) < 3:
        print("usage: python -I tools/rename_symbols.py TABLE FILE...")
        return 2
    table = read_table(sys.argv[1])

    # Each file is written back only when a name changed. Text mode would translate the line
    # ends on reading and writing; bytes keep the CRLF or LF line ends of each file.
    count = 0
    for name in sys.argv[2:]:
        path = Path(name)
        text = path.read_bytes().decode("utf-8")
        if path.suffix in SOURCE_SUFFIXES:
            renamed = rename_code(text, table)
        else:
            renamed = rename_in_backticks(text, table)
        if renamed != text:
            path.write_bytes(renamed.encode("utf-8"))
            count += 1
    print(f"{count} files changed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
