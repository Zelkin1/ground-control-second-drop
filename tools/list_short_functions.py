# list_short_functions.py lists the functions of the C++ sources and headers whose body holds one
# or two statements, with their calls, for the code style rule on short functions. It reads the
# same sources as check_duplicates.py, with its parser. A statement is each `;` outside
# parentheses and each `if`, `for`, `while`, `switch`, or `do`, so that a statement wrapped over
# several lines counts once.

import collections
import dataclasses
import pathlib
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402

MAX_STATEMENTS = 2                      # most statements in the body of a short function
CONTROL_KEYWORDS = {"if", "for", "while", "switch", "do"}
# Tokens that end the declaration before a function definition, in the search for `static`.
DECLARATION_ENDS = {";", "{", "}"}


# One function definition, or all overloads of one function name.
@dataclasses.dataclass
class Function:
    path: str                           # path of the first definition from the project root
    name: str                           # qualified as in the first definition
    line: int                           # line of the opening brace of the first definition
    namespace: str                      # namespaces around the definition and in its name
    is_local: bool                      # in an anonymous namespace or `static`
    statement_count: int                # largest statement count of its definitions
    caller_paths: list = dataclasses.field(default_factory=list)        # file of each call
    pointer_use_count: int = 0          # uses without a call, such as a callback in a table


# `count_statements` returns the statement count of the body `tokens`. A `do` loop counts once,
# without its closing `while` and `;`, and a lambda inside parentheses counts with its statement.
def count_statements(tokens):
    count = 0
    depth = 0                           # parenthesis depth
    brace_depth = 0
    open_do_depths = []                 # brace depths of the `do` loops whose `while` is ahead
    is_do_end = False                   # the next `;` closes a `do` loop
    previous = ""
    for text, _ in tokens:
        is_do_while = text == "while" and previous == "}" and open_do_depths[-1:] == [brace_depth]
        if text == "(":
            depth += 1
        elif text == ")":
            depth -= 1
        elif depth > 0:
            pass
        elif text == "{":
            brace_depth += 1
        elif text == "}":
            brace_depth -= 1
        elif is_do_while:
            open_do_depths.pop()
            is_do_end = True
        elif text == ";" and is_do_end:
            is_do_end = False
        elif text == ";" or text in CONTROL_KEYWORDS:
            count += 1
            if text == "do":
                open_do_depths.append(brace_depth)
        previous = text
    return count


# `is_static_definition` tells whether the definition whose body the brace at token `index`
# opens holds `static` before that brace.
def is_static_definition(tokens, index):
    i = index - 1
    while i >= 0 and tokens[i][0] not in DECLARATION_ENDS:
        if tokens[i][0] == "static":
            return True
        i -= 1
    return False


# `scan_file` returns the function definitions at namespace scope in the `tokens` of `path`, and
# per token, the namespace where its unqualified names are looked up and whether it is in a body.
def scan_file(path, tokens):
    definitions = []
    token_namespaces = [""] * len(tokens)
    is_in_body = [False] * len(tokens)
    open_braces = []                    # per open brace: its namespace name, or False

    i = 0
    while i < len(tokens):
        namespace = "::".join(name for name in open_braces if name)
        token_namespaces[i] = namespace
        text = tokens[i][0]
        if text == "}":
            if open_braces:
                open_braces.pop()
        elif text == "{":
            is_namespace_scope = all(name is not False for name in open_braces)
            name = check_duplicates.find_function_name(tokens, i) if is_namespace_scope else None
            if name:
                end = check_duplicates.find_closing_brace(tokens, i)

                # Inside the body, names are also looked up in the namespace of the function
                # name, as in `coord::doMotionsMeet`.
                qualifier = name.rpartition("::")[0]
                function_namespace = "::".join(part for part in (namespace, qualifier) if part)

                definitions.append(Function(
                    path=path,
                    name=name,
                    line=tokens[i][1],
                    namespace=function_namespace,
                    is_local=None in open_braces or is_static_definition(tokens, i),
                    statement_count=count_statements(tokens[i + 1:end]),
                ))

                for j in range(i, end + 1):
                    token_namespaces[j] = function_namespace
                    is_in_body[j] = True

                i = end
            elif check_duplicates.opens_namespace(tokens, i):
                open_braces.append(check_duplicates.read_namespace_name(tokens, i))
            else:
                open_braces.append(False)
        i += 1
    return definitions, token_namespaces, is_in_body


# `is_visible` tells whether a use in the file at `path` and the namespace `namespace`, with
# `qualifier` (`None` when unqualified), names `function`, looked up from `namespace` outward.
def is_visible(function, path, namespace, qualifier):
    if function.is_local:
        is_file_visible = path == function.path or function.path.endswith(".h")
        return is_file_visible and qualifier is None

    target = function.namespace
    if qualifier is None:
        return target == "" or namespace == target or namespace.startswith(target + "::")
    if qualifier == target or target.endswith("::" + qualifier):
        return True
    return namespace != "" and namespace + "::" + qualifier == target


# `count_uses` adds to each function of `by_name` its calls and its other uses in the file at
# `path`. A name followed by a parenthesis outside a function body declares the function.
def count_uses(by_name, path, tokens, token_namespaces, is_in_body):
    for i, (text, _) in enumerate(tokens):
        functions = by_name.get(text)
        if not functions:
            continue

        name, start = check_duplicates.read_qualified_name(tokens, i)
        previous = tokens[start - 1][0] if start > 0 else ""
        if previous in (".", "->"):
            continue

        qualifier = name.rpartition("::")[0] if "::" in name else None
        is_call = check_duplicates.find_following_token(tokens, i) == "("
        if is_call and not is_in_body[i]:
            continue

        for function in functions:
            if not is_visible(function, path, token_namespaces[i], qualifier):
                continue
            if is_call:
                function.caller_paths.append(path)
            else:
                function.pointer_use_count += 1


# `read_short_functions` returns the functions whose definitions all hold at most
# `MAX_STATEMENTS` statements, with their calls and other uses in all sources.
def read_short_functions():
    files = []
    functions = {}
    for source in check_duplicates.list_sources():
        path = source.relative_to(check_duplicates.ROOT).as_posix()
        code = check_duplicates.strip_code(source.read_text(encoding="utf-8"))
        tokens = check_duplicates.tokenize(code)
        definitions, token_namespaces, is_in_body = scan_file(path, tokens)
        files.append((path, tokens, token_namespaces, is_in_body))

        # Overloads share one entry; a local function belongs to its own file.
        for definition in definitions:
            short_name = definition.name.rpartition("::")[2]
            local_path = definition.path if definition.is_local else None
            key = (short_name, definition.namespace, local_path)
            if key in functions:
                function = functions[key]
                function.statement_count = max(function.statement_count,
                                               definition.statement_count)
            else:
                functions[key] = definition

    by_name = collections.defaultdict(list)
    for (short_name, _, _), function in functions.items():
        if function.statement_count <= MAX_STATEMENTS:
            by_name[short_name].append(function)

    for path, tokens, token_namespaces, is_in_body in files:
        count_uses(by_name, path, tokens, token_namespaces, is_in_body)

    return [function for same_name in by_name.values() for function in same_name]


# `main` prints one row per short function, and the totals for each statement count.
def main():
    if sys.argv[1:]:
        print("usage: python -I tools/list_short_functions.py")
        return 2

    functions = read_short_functions()
    functions.sort(key=lambda function: (function.statement_count, len(function.caller_paths),
                                         function.path, function.line))
    print("statements\tcalls\tcalls from other files\tother uses\tname\tdefinition")
    for function in functions:
        other_file_calls = sum(1 for path in function.caller_paths if path != function.path)
        short_name = function.name.rpartition("::")[2]
        full_name = "::".join(part for part in (function.namespace, short_name) if part)
        local_mark = " (local)" if function.is_local else ""

        print(f"{function.statement_count}\t{len(function.caller_paths)}\t{other_file_calls}\t"
              f"{function.pointer_use_count}\t{full_name}{local_mark}\t"
              f"{function.path}:{function.line}")

    # The rule on short functions depends on the statement count, the calling files, and the calls.
    for statement_count in range(1, MAX_STATEMENTS + 1):
        group = [function for function in functions
                 if function.statement_count == statement_count]

        # A function without calls, such as a callback, is called from no file.
        own_file_functions = [function for function in group if function.caller_paths and
                              all(path == function.path for path in function.caller_paths)]

        call_count = sum(len(function.caller_paths) for function in group)
        one_call_count = sum(1 for function in own_file_functions
                             if len(function.caller_paths) == 1)

        print(f"{statement_count} statements: {len(group)} functions, {call_count} calls; "
              f"{len(own_file_functions)} called only from their own file, {one_call_count} of "
              f"them once")
    return 0


if __name__ == "__main__":
    sys.exit(main())
