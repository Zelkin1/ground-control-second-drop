# list_long_comments.py lists the function overviews and the comments inside function bodies that
# take more than `MAX_COMMENT_LINES` lines, for the line limits of the code-comments skill.
#
# It finds the function bodies of the C++ sources listed by check_duplicates.py with the parser of
# that script, and those of the Python files of the project with `ast`. A function overview is the
# comment block right above a function header, or the docstring of a Python function. An empty
# comment line ends the counted lines, because a sketch after it does not count toward the limit.
#
# With `--show PATH_PREFIX`, it prints each long comment of the files under that prefix instead,
# with the `SHOWN_CODE_LINES` lines after it, so that rewrites can be drafted from one listing.

import ast
import pathlib
import subprocess
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402

MAX_COMMENT_LINES = 2
SHOWN_CODE_LINES = 2                   # code lines printed after each comment by `--show`
PYTHON_FOLDERS = ["mod", "simulator", "tools"]
# First words of the column-0 lines that hold a parenthesis but start no function header.
NON_FUNCTION_WORDS = {"static_assert", "using", "struct", "enum", "namespace", "class",
                      "typedef", "union", "return"}


# `read_comment_blocks` returns the runs of comment lines in `lines` that start with `marker`, as
# pairs of their first line index and their line texts without the marker.
def read_comment_blocks(lines, marker):
    blocks = []
    start = None
    for i, line in enumerate(lines + [""]):
        if line.lstrip().startswith(marker):
            if start is None:
                start = i
            continue
        if start is not None:
            texts = [text.lstrip()[len(marker):].strip() for text in lines[start:i]]
            blocks.append((start, texts))
            start = None
    return blocks


# `count_text_lines` returns the number of lines of `texts` before its first empty line.
def count_text_lines(texts):
    for i, text in enumerate(texts):
        if not text:
            return i
    return len(texts)


# `is_cpp_function_header` tells whether the C++ line `line` starts a function definition or
# declaration at namespace scope.
def is_cpp_function_header(line):
    if not line or line[0] in " \t#}{/":
        return False
    first_word = line.split()[0].rstrip("(")
    if first_word in NON_FUNCTION_WORDS:
        return False
    if first_word == "template":
        return True
    parenthesis_index = line.find("(")
    return parenthesis_index > 0 and "=" not in line[:parenthesis_index]


# `find_cpp_bodies` returns the first and final line numbers of each function body in the C++
# source `text`. The range of a body also covers its lambdas and local structs.
def find_cpp_bodies(text):
    tokens = check_duplicates.tokenize(check_duplicates.strip_code(text))
    bodies = []
    i = 0
    while i < len(tokens):
        if tokens[i][0] == "{" and check_duplicates.find_function_name(tokens, i):
            end = check_duplicates.find_closing_brace(tokens, i)
            bodies.append((tokens[i][1], tokens[end][1]))
            i = end
        i += 1
    return bodies


# `list_cpp_comments` returns one row (kind, path, line number, line count) for each long
# overview or body comment of the C++ file at `path`.
def list_cpp_comments(path):
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()
    bodies = find_cpp_bodies(text)
    relative_path = path.relative_to(check_duplicates.ROOT).as_posix()
    rows = []
    for start, texts in read_comment_blocks(lines, "//"):
        count = count_text_lines(texts)
        if count <= MAX_COMMENT_LINES:
            continue

        # Line numbers start at 1, list indexes at 0.
        line_number = start + 1
        next_index = start + len(texts)
        next_line = lines[next_index] if next_index < len(lines) else ""
        is_in_body = any(first < line_number < final for first, final in bodies)
        if is_in_body:
            rows.append(("body", relative_path, line_number, count))
        elif is_cpp_function_header(next_line):
            rows.append(("overview", relative_path, line_number, count))
    return rows


# `list_python_paths` returns the Python files of `PYTHON_FOLDERS` that git tracks or would add,
# without the ignored ones, such as the toolchain.
def list_python_paths():
    output = subprocess.run(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", *PYTHON_FOLDERS],
        cwd=check_duplicates.ROOT, capture_output=True, text=True, check=True).stdout
    relative_paths = sorted(set(output.splitlines()))
    paths = [check_duplicates.ROOT / line for line in relative_paths]
    return [path for path in paths if path.suffix == ".py" and path.is_file()]


# `list_python_comments` returns one row (kind, path, line number, line count) for each long
# overview, docstring, or body comment of the Python file at `path`.
def list_python_comments(path):
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()
    relative_path = path.relative_to(check_duplicates.ROOT).as_posix()
    functions = [node for node in ast.walk(ast.parse(text))
                 if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))]

    # A function header starts at its first decorator; `ast` numbers lines from 1.
    header_lines = {min([node.lineno] + [decorator.lineno for decorator in node.decorator_list])
                    for node in functions}
    bodies = [(node.lineno, node.end_lineno) for node in functions]
    rows = []
    for node in functions:
        docstring = ast.get_docstring(node, clean=True)
        count = count_text_lines(docstring.splitlines()) if docstring else 0
        if count > MAX_COMMENT_LINES:
            rows.append(("docstring", relative_path, node.body[0].lineno, count))

    # The block at line 1 is the file overview, which has no line limit.
    for start, texts in read_comment_blocks(lines, "#"):
        count = count_text_lines(texts)
        line_number = start + 1
        if count <= MAX_COMMENT_LINES or line_number == 1:
            continue
        is_in_body = any(first < line_number <= final for first, final in bodies)
        if line_number + len(texts) in header_lines:
            rows.append(("overview", relative_path, line_number, count))
        elif is_in_body:
            rows.append(("body", relative_path, line_number, count))
    return rows


# `find_block_end` returns the index of the line after the comment or docstring that starts at
# index `start` of `lines`.
def find_block_end(lines, start, kind, marker):
    if kind == "docstring":
        if lines[start].count('"""') >= 2:
            return start + 1
        end = start + 1
        while end < len(lines) and '"""' not in lines[end]:
            end += 1
        return end + 1

    end = start
    while end < len(lines) and lines[end].lstrip().startswith(marker):
        end += 1
    return end


# `print_blocks` prints each comment of `rows` whose file path starts with `prefix`, followed by
# the code lines after it, marked with `>>`.
def print_blocks(rows, prefix):
    sys.stdout.reconfigure(encoding="utf-8")   # the sources hold some non-ASCII characters
    file_lines = {}
    for kind, path, line_number, count in sorted(rows, key=lambda row: (row[1], row[2])):
        if not path.startswith(prefix):
            continue
        if path not in file_lines:
            text = (check_duplicates.ROOT / path).read_text(encoding="utf-8")
            file_lines[path] = text.splitlines()

        lines = file_lines[path]
        marker = "#" if path.endswith(".py") else "//"
        start = line_number - 1
        end = find_block_end(lines, start, kind, marker)
        print(f"=== {path}:{line_number} {kind}")
        print("\n".join(lines[start:end]))
        shown_end = end + SHOWN_CODE_LINES
        for line in lines[end:shown_end]:
            print(f"    >> {line}")


# `main` prints one row per long comment, then the count of each kind, or with `--show` the
# comments themselves.
def main():
    arguments = sys.argv[1:]
    is_show_mode = len(arguments) == 2 and arguments[0] == "--show"
    if arguments and not is_show_mode:
        print("usage: python -I tools/list_long_comments.py [--show PATH_PREFIX]")
        return 2

    rows = []
    for path in check_duplicates.list_sources():
        rows.extend(list_cpp_comments(path))
    for path in list_python_paths():
        rows.extend(list_python_comments(path))
    if is_show_mode:
        print_blocks(rows, arguments[1])
        return 0

    for kind, path, line_number, count in rows:
        print(f"{kind}\t{count}\t{path}:{line_number}")
    kinds = sorted({row[0] for row in rows})
    kind_counts = [f"{sum(1 for row in rows if row[0] == kind)} {kind}" for kind in kinds]
    print("; ".join(kind_counts))
    return 0


if __name__ == "__main__":
    sys.exit(main())
