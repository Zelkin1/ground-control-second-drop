// This header holds the text helpers shared by the loader and the rest of the mod: a search that
// ignores letter case, the folder part of a path, the trim of white space, the split of a
// settings line, and the parse of numbers.
#pragma once

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <tuple>

// `containsIgnoringCase` returns whether `part` appears anywhere in `text`, in any letter case.
inline bool containsIgnoringCase(const char *text, const char *part) {
    std::size_t length = std::strlen(part);
    for (; *text != '\0'; text++) {
        if (_strnicmp(text, part, length) == 0)
            return true;
    }
    return false;
}


// `findFolderLength` returns the length of the folder part of `path`, up to and including its
// last slash or backslash, which is also the index of the file name; 0 when `path` has no folder.
inline int findFolderLength(const char *path) {
    int folderLength = 0;
    for (int i = 0; path[i] != '\0'; i++) {
        if (path[i] == '/' || path[i] == '\\')
            folderLength = i + 1;
    }
    return folderLength;
}


// `trimSpaces` cuts the white space off the end of `text` in place, and returns a pointer to the
// first character of `text` that is not white space.
inline char *trimSpaces(char *text) {
    while (std::isspace(static_cast<unsigned char>(*text)) != 0) {
        text++;
    }
    int length = static_cast<int>(std::strlen(text));
    char *end = &text[length];
    while (end > text && std::isspace(static_cast<unsigned char>(end[-1])) != 0) {
        end--;
    }
    *end = '\0';
    return text;
}


// `splitSettingLine` cuts the comment after '#' off a settings `line` and splits the rest at '='
// into the trimmed name and value, which point into `line`. Returns no value without '='.
[[nodiscard]] inline std::optional<std::tuple<const char *, const char *>> splitSettingLine(
    char *line) {

    char *comment = std::strchr(line, '#');
    if (comment)
        *comment = '\0';

    char *separator = std::strchr(line, '=');
    if (!separator)
        return std::nullopt;

    *separator = '\0';
    const char *name = trimSpaces(line);
    const char *value = trimSpaces(&separator[1]);
    return std::tuple{name, value};
}


// `readWholeNumber` returns the decimal whole number that makes up `text` after any leading white
// space, or no value when there is none, other text follows it, or it lies outside `int`.
[[nodiscard]] inline std::optional<int> readWholeNumber(const char *text) {
    static_assert(sizeof(long) == sizeof(int));

    // `strtol` returns its limit for a number out of range, and tells only through `errno`.
    errno = 0;
    char *end;
    int number = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE)
        return std::nullopt;
    return number;
}


// `readNumber` returns the number that makes up `text` after any leading white space, or no value
// when there is none, other text follows it, or it is not a finite `float`.
[[nodiscard]] inline std::optional<float> readNumber(const char *text) {
    // `strtof` tells a number out of range only through `errno`, and also reads "inf" and "nan".
    errno = 0;
    char *end;
    float number = std::strtof(text, &end);
    bool isFullyRead = end != text && *end == '\0';
    bool isInRange = errno != ERANGE && std::isfinite(number);
    if (!isFullyRead || !isInRange)
        return std::nullopt;
    return number;
}
