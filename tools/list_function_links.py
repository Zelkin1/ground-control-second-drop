# list_function_links.py prints, for each given C or C++ source or header, its functions with the
# functions of the same file that each one calls, the public functions of the other given sources
# that it calls, the functions of the project headers that it calls, and the file variables that
# it reads or writes, for the diagrams of `STRUCTURE.md`. A header block lists the inline and
# template functions that the header defines. A variable of another given file counts when that
# file does not keep it private. It reads the files with the parser of check_duplicates.py and
# list_module_state.py, and marks their entry points as list_module_state.py does. A call counts
# as a call into another source when its namespace names a function of that source, and as a call
# into a header when its name, with its namespace, is that of a function that a header defines.
#
# Usage: python tools/list_function_links.py mod/pathfinding/sim.h mod/pathfinding/maps.cpp [more]

import pathlib
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402
import list_module_state  # noqa: E402


# `print_file_block` prints the path of a file, the variables that its functions can use, and
# one row per function: name, line, entry mark, calls, calls into other sources and into headers,
# and state.
def print_file_block(path, variable_names, rows):
    print(f"=== {path.relative_to(check_duplicates.ROOT).as_posix()}")
    print(f"variables: {', '.join(variable_names)}")
    for name, line, is_entry, called, called_outside, called_headers, used in rows:
        entry_mark = " entry" if is_entry else ""
        print(f"{name}:{line}{entry_mark} | calls: {', '.join(called)}"
              f" | other files: {', '.join(called_outside)}"
              f" | headers: {', '.join(called_headers)} | state: {', '.join(used)}")


# `find_header_functions` returns the functions that the project headers define, by name with
# their namespaces, with the names of the headers that define them.
def find_header_functions():
    headers = [path for path in check_duplicates.list_sources() if path.suffix == ".h"]
    header_functions = {}
    for path, (_, _, _, functions) in list_module_state.scan_sources(headers).items():
        for function in functions:
            header_functions.setdefault(function.qualified_name, set()).add(path.name)
    return header_functions


# `format_calls` returns each name of `names` without its namespace, followed by the files of
# `defining_files` that define it, sorted.
def format_calls(names, defining_files):
    calls = []
    for name in names:
        files = ", ".join(sorted(defining_files[name]))
        calls.append(f"{name.split('::')[-1]} ({files})")
    return sorted(calls)


# `collect_cpp_links` returns the links of each C++ source or header in `paths`: its path, the
# variables that its functions can use, and the rows of `print_file_block`.
def collect_cpp_links(paths):
    links = []
    scans = list_module_state.scan_sources(paths)
    header_functions = find_header_functions()
    for path, (_, tokens, declarations, functions) in scans.items():
        variables = [declaration.name for declaration in declarations if declaration.is_mutable]
        own_names = {function.name.split("::")[-1] for function in functions}
        own_qualified_names = {function.qualified_name for function in functions}

        # The public variables of the other files, and the functions defined with a namespace in
        # the other sources, by qualified name with their files.
        defining_files = {}
        for other_path, (_, _, other_declarations, defined_functions) in scans.items():
            if other_path == path:
                continue
            variables += [declaration.name for declaration in other_declarations
                          if declaration.is_mutable and not declaration.is_private]
            if other_path.suffix == ".h":
                continue
            for function in defined_functions:
                if "::" in function.name:
                    defining_files.setdefault(function.name, set()).add(other_path.name)

        # A header function of the current file is one of its own calls. One without a
        # namespace that has the short name of a function of the current file is too.
        header_files = {name: files for name, files in header_functions.items()
                        if name not in own_qualified_names
                        and ("::" in name or name not in own_names)}

        rows = []
        for function in functions:
            short_name = function.name.split("::")[-1]
            function_tokens = tokens[function.start:function.end + 1]

            # Each call into another file becomes one token with its namespace, so that a
            # function of the current file with the same short name does not match it.
            joined_tokens = []
            for i, (text, line) in enumerate(function_tokens):
                qualified_name, start = check_duplicates.read_qualified_name(function_tokens, i)
                is_outside = qualified_name in defining_files or qualified_name in header_files
                if "::" in qualified_name and is_outside:
                    kept_count = len(joined_tokens) - (i - start)
                    del joined_tokens[kept_count:]
                    text = qualified_name
                joined_tokens.append((text, line))

            called = [name for name in
                      list_module_state.find_used_variables(joined_tokens, own_names)
                      if name != short_name]
            outside_names = list_module_state.find_used_variables(joined_tokens, defining_files)
            header_names = list_module_state.find_used_variables(joined_tokens, header_files)
            used = list_module_state.find_used_variables(function_tokens, variables)
            rows.append([short_name, function.line, function.is_entry, called,
                         format_calls(outside_names, defining_files),
                         format_calls(header_names, header_files), used])

        links.append((path, variables, rows))
    return links


def main():
    paths = [pathlib.Path(argument).resolve() for argument in sys.argv[1:]]
    for path, variables, rows in collect_cpp_links(paths):
        print_file_block(path, variables, rows)


if __name__ == "__main__":
    main()
