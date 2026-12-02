#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Source-level C++ declarations of the MNE-CPP libraries (lexer, namespace-scope chunks, classes).
"""Read the namespace-scope declarations of C++ sources without a build.

Shared by ``check_duplicate_symbols.py --classes`` (D30, class names unique across the SDK) and
``audit_reachability.py`` (D31, code is reached or removed).

* :func:`lex` turns a source into tokens. Comments are dropped, string literals become a ``""`` token, character
  and number literals are dropped; identifiers of preprocessor directives other than ``#include`` are kept
  separately.
* :func:`parse_chunks` splits a token stream into the declarations at namespace scope ("chunks"): a class
  definition with its body, an out-of-line member definition, a free function, a variable, an alias, a macro
  invocation. Each chunk has a *key*: the class it belongs to (class bodies and member definitions), the name it
  declares (functions, variables, aliases), or ``None`` (belongs to the file). Forward declarations are dropped.
* :func:`collect_classes` lists every class, struct and enum class defined at namespace scope in the headers
  under ``src/libs``: no nested classes, forward declarations, template specialisations, or classes inside a
  ``detail`` or anonymous namespace. Private headers count: names are unique across the SDK.

The parser is a heuristic for the code style of this repository, not a C++ front end: it does not evaluate the
preprocessor (both branches of an ``#if`` are read) and does not resolve names.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
LIBS_DIR = REPO_ROOT / "src" / "libs"
HEADER_SUFFIXES = (".h", ".hpp")
SOURCE_SUFFIXES = (".h", ".hpp", ".cpp", ".cc", ".cxx", ".c", ".inl", ".mm")
SKIP_DIRS = {"3rdparty", "external"}

CLASS_KEYS = {"class", "struct", "union"}
SPECIFIERS = {"inline", "static", "constexpr", "consteval", "constinit", "export", "thread_local", "mutable"}
ATTRIBUTE_CALLS = {"alignas", "__declspec", "__attribute__", "Q_DECL_DEPRECATED_X"}
HIDDEN_NAMESPACES = {"", "detail"}
NOT_NAMES = {"static_assert", "sizeof", "alignof", "decltype", "typeid", "noexcept", "requires", "return"}

_ALL_CAPS = re.compile(r"^[A-Z][A-Z0-9_]*$")
_IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
IDENTIFIER = _IDENT
_NUMBER = re.compile(r"(?:\d|\.\d)(?:[0-9A-Za-z_.]|'(?=[0-9A-Za-z])|(?<=[eEpP])[+-])*")
_RAW_STRING = re.compile(r'(?:u8|u|U|L)?R"([^ ()\\\t\n]{0,16})\(')
_STRING_PREFIX = re.compile(r'(?:u8|u|U|L)?(?=["\'])')
_DIRECTIVE = re.compile(r"\s*(\w+)")
_OPERATOR = re.compile(r"->|<<=|>>=|[=!<>+\-*/%&|^]=|&&|\|\|")


@dataclass(frozen=True)
class Token:
    """One token: ``kind`` is ``id``, ``str`` or ``punct``."""

    text: str
    line: int
    kind: str


@dataclass
class Chunk:
    """One declaration at namespace scope."""

    path: Path
    key: str | None
    kind: str
    tokens: list[Token]
    namespaces: tuple[str, ...]
    declared_class: str | None = None
    header_tokens: list[Token] = field(default_factory=list)
    chain: tuple[str, ...] = ()

    @property
    def start_line(self) -> int:
        return self.tokens[0].line if self.tokens else 0

    @property
    def end_line(self) -> int:
        return self.tokens[-1].line if self.tokens else 0

    @property
    def member(self) -> str | None:
        """The member name of an out-of-line member definition (``bar`` of ``Foo::bar``)."""
        return self.chain[-1] if self.kind == "member" and len(self.chain) > 1 else None

    @property
    def hidden(self) -> bool:
        """Inside an anonymous or ``detail`` namespace."""
        return any(name in HIDDEN_NAMESPACES for name in self.namespaces)


@dataclass(frozen=True)
class ClassDecl:
    """A class, struct or enum class defined at namespace scope in a library header."""

    name: str
    header: str
    line: int
    library: str
    kind: str


def is_all_caps(text: str) -> bool:
    return bool(_ALL_CAPS.match(text)) and len(text) > 1


# ----------------------------------------------------------------------------------------------------------------
# Lexer
# ----------------------------------------------------------------------------------------------------------------


def _skip_quoted(text: str, i: int, quote: str) -> int:
    """Index after the literal whose opening ``quote`` is at ``i``."""
    n = len(text)
    i += 1
    while i < n:
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == quote or c == "\n":
            return i + 1
        i += 1
    return n


def lex(text: str) -> tuple[list[Token], list[Token]]:
    """Code tokens and the identifier tokens of preprocessor directives (``#include`` dropped)."""
    tokens: list[Token] = []
    pp_tokens: list[Token] = []
    n = len(text)
    i = 0
    line = 1
    line_start = True
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            line_start = True
            i += 1
            continue
        if c in " \t\r\f\v":
            i += 1
            continue
        if c == "#" and line_start:
            j = i + 1
            while j < n:
                if text[j] == "\n" and text[j - 1] != "\\" and not (text[j - 1] == "\r" and text[j - 2] == "\\"):
                    break
                if text.startswith("/*", j):
                    end = text.find("*/", j + 2)
                    j = n if end < 0 else end + 2
                    continue
                j += 1
            directive = text[i + 1:j]
            match = _DIRECTIVE.match(directive)
            if match and match.group(1) not in ("include", "include_next", "import", "pragma"):
                inner, _ = lex(directive.replace("\\\n", " \n"))
                pp_tokens.extend(Token(t.text, line + t.line - 1, t.kind) for t in inner if t.kind == "id")
            line += text.count("\n", i, j)
            i = j
            continue
        line_start = False
        if c == "/" and text.startswith("//", i):
            end = text.find("\n", i)
            i = n if end < 0 else end
            continue
        if c == "/" and text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            line += text.count("\n", i, end)
            i = end
            continue
        raw = _RAW_STRING.match(text, i)
        if raw:
            close = text.find(")" + raw.group(1) + '"', raw.end())
            end = n if close < 0 else close + len(raw.group(1)) + 2
            tokens.append(Token('""', line, "str"))
            line += text.count("\n", i, end)
            i = end
            continue
        prefix = _STRING_PREFIX.match(text, i)
        if prefix and (prefix.end() > i or c in "\"'"):
            quote = text[prefix.end()]
            end = _skip_quoted(text, prefix.end(), quote)
            if quote == '"':
                tokens.append(Token('""', line, "str"))
            line += text.count("\n", i, end)
            i = end
            continue
        if c.isdigit() or (c == "." and i + 1 < n and text[i + 1].isdigit()):
            i = _NUMBER.match(text, i).end()
            continue
        ident = _IDENT.match(text, i)
        if ident:
            tokens.append(Token(ident.group(0), line, "id"))
            i = ident.end()
            continue
        if text.startswith("::", i):
            tokens.append(Token("::", line, "punct"))
            i += 2
            continue
        operator = _OPERATOR.match(text, i)
        if operator:
            tokens.append(Token(operator.group(0), line, "punct"))
            i = operator.end()
            continue
        tokens.append(Token(c, line, "punct"))
        i += 1
    return tokens, pp_tokens


# ----------------------------------------------------------------------------------------------------------------
# Chunks
# ----------------------------------------------------------------------------------------------------------------

_OPEN = {"(": ")", "[": "]", "{": "}"}


def balanced(tokens: list[Token], i: int) -> int:
    """Index after the group opened at ``i`` (``(``, ``[``, ``{`` or ``<``)."""
    opening = tokens[i].text
    closing = ">" if opening == "<" else _OPEN[opening]
    depth = 0
    n = len(tokens)
    while i < n:
        text = tokens[i].text
        if text == opening:
            depth += 1
        elif text == closing:
            depth -= 1
            if depth == 0:
                return i + 1
        elif opening == "<" and text in (";", "{", "}"):
            return i
        i += 1
    return n


def _strip_prefix(header: list[Token]) -> tuple[list[Token], bool]:
    """Drop template heads, attributes, specifiers and export macros in front of a declaration."""
    typedef = False
    i = 0
    n = len(header)
    while i < n:
        text = header[i].text
        if text == "template":
            i += 1
            if i < n and header[i].text == "<":
                i = balanced(header, i)
            continue
        if text == "[" and i + 1 < n and header[i + 1].text == "[":
            i = balanced(header, i)
            continue
        if text in ATTRIBUTE_CALLS and i + 1 < n and header[i + 1].text == "(":
            i = balanced(header, i + 1)
            continue
        if text in SPECIFIERS or text == "extern":
            i += 1
            continue
        if text == "typedef":
            typedef = True
            i += 1
            continue
        if header[i].kind == "id" and is_all_caps(text) and not (i + 1 < n and header[i + 1].text == "("):
            i += 1
            continue
        break
    return header[i:], typedef


def _top_level_index(tokens: list[Token], wanted: set[str]) -> int:
    """First index of a token in ``wanted`` outside parentheses, brackets and template arguments."""
    depth = 0
    angle = 0
    for i, token in enumerate(tokens):
        text = token.text
        if text in ("(", "["):
            if depth == 0 and angle == 0 and text in wanted:
                return i
            depth += 1
        elif text in (")", "]"):
            depth = max(0, depth - 1)
        elif text == "<" and depth == 0 and i > 0 and tokens[i - 1].kind == "id" and tokens[i - 1].text != "operator":
            angle += 1
        elif text == ">" and depth == 0 and angle > 0:
            angle -= 1
        elif depth == 0 and angle == 0 and text in wanted and not (i > 0 and tokens[i - 1].text == "operator"):
            return i
    return len(tokens)


def _chain_before(tokens: list[Token], end: int) -> list[str]:
    """The qualified name ``A::B::c`` that ends just before ``end``."""
    chain: list[str] = []
    i = end - 1
    while i >= 0 and tokens[i].text == "]":
        depth = 0
        while i >= 0:
            if tokens[i].text == "]":
                depth += 1
            elif tokens[i].text == "[":
                depth -= 1
                if depth == 0:
                    i -= 1
                    break
            i -= 1
    while i >= 0:
        if tokens[i].text == ">":
            depth = 0
            while i >= 0:
                if tokens[i].text == ">":
                    depth += 1
                elif tokens[i].text == "<":
                    depth -= 1
                    if depth == 0:
                        i -= 1
                        break
                i -= 1
            if not chain:
                continue
        if i < 0 or tokens[i].kind != "id":
            break
        chain.insert(0, tokens[i].text)
        i -= 1
        if i >= 0 and tokens[i].text == "~":
            i -= 1
        if i >= 0 and tokens[i].text == "::":
            i -= 1
            continue
        break
    return chain


def _owner(chain: list[str], namespace_names: set[str]) -> tuple[str | None, bool]:
    """(key, is_member) of a declarator chain; leading namespace names are not owners."""
    rest = list(chain)
    while len(rest) > 1 and rest[0] in namespace_names:
        rest.pop(0)
    if not rest:
        return None, False
    if len(rest) > 1:
        return rest[0], True
    return rest[0], False


def _class_header(header: list[Token]) -> tuple[str, str | None, bool, bool, bool] | None:
    """Analyse ``class|struct|union|enum [class] NAME ...``.

    Returns (kind, name, qualified, specialisation, definition) or None when the header is not a class head.
    """
    if not header or header[0].text not in CLASS_KEYS | {"enum"}:
        return None
    kind = header[0].text
    i = 1
    n = len(header)
    if kind == "enum":
        if i < n and header[i].text in ("class", "struct"):
            kind = "enum class"
            i += 1
    groups: list[list[str]] = []
    while i < n:
        text = header[i].text
        if text == "[" and i + 1 < n and header[i + 1].text == "[":
            i = balanced(header, i)
            continue
        if text in ATTRIBUTE_CALLS and i + 1 < n and header[i + 1].text == "(":
            i = balanced(header, i + 1)
            continue
        if header[i].kind == "id" and text != "final":
            if i > 0 and header[i - 1].text == "::" and groups:
                groups[-1].append(text)
            else:
                groups.append([text])
            i += 1
            continue
        if text == "::":
            i += 1
            continue
        break
    name_group = groups[-1] if groups else []
    specialisation = False
    if i < n and header[i].text == "<":
        specialisation = True
        i = balanced(header, i)
    if i < n and header[i].text == "final":
        i += 1
    following = header[i].text if i < n else ""
    definition = following in ("{", ":") and header[-1].text == "{"
    if not definition and following != ";" and following != "":
        return None
    name = name_group[-1] if name_group else None
    return kind, name, len(name_group) > 1, specialisation, definition


def _analyse(path: Path, tokens: list[Token], namespaces: tuple[str, ...], namespace_names: set[str],
             macro: bool) -> Chunk | None:
    """Classify one namespace-scope declaration."""
    if macro:
        inner = [t for t in tokens[2:] if t.kind == "id" and not is_all_caps(t.text)]
        key = inner[-1].text if inner else None
        return Chunk(path, key, "macro", tokens, namespaces, header_tokens=tokens)
    end = _top_level_index(tokens, {"{", ";", "="})
    header, typedef = _strip_prefix(tokens[:end + 1] if end < len(tokens) else tokens)
    if header and header[-1].text in ("{", ";", "="):
        region = header[:-1]
    else:
        region = header
    if not region:
        return None
    first = region[0].text
    if first == "using":
        if len(region) > 1 and region[1].text == "namespace":
            return Chunk(path, None, "file", tokens, namespaces, header_tokens=region)
        if len(region) > 1 and region[1].kind == "id" and end < len(tokens) and tokens[end].text == "=":
            return Chunk(path, region[1].text, "alias", tokens, namespaces, header_tokens=region)
        chain = _chain_before(region, len(region))
        return Chunk(path, chain[-1] if chain else None, "alias", tokens, namespaces, header_tokens=region)
    head = _class_header(header)
    if head is not None:
        kind, name, qualified, specialisation, definition = head
        if not definition:
            return None
        if qualified:
            chain = _class_qualified_chain(header)
            key, _ = _owner(chain, namespace_names)
            return Chunk(path, key, "member", tokens, namespaces, header_tokens=region, chain=tuple(chain))
        if specialisation:
            return Chunk(path, name, "specialisation", tokens, namespaces, header_tokens=region)
        if kind == "enum" or name is None:
            if typedef:
                trailing = [t for t in tokens[_closing_brace(tokens):] if t.kind == "id"]
                if trailing:
                    return Chunk(path, trailing[-1].text, "alias", tokens, namespaces, header_tokens=region)
            return Chunk(path, None, "file", tokens, namespaces, header_tokens=region)
        declared = name if kind in ("class", "struct", "enum class") else None
        return Chunk(path, name, "class", tokens, namespaces, declared_class=declared, header_tokens=region)
    paren = _top_level_index(region, {"("})
    if paren < len(region):
        operator = next((k for k in range(paren) if region[k].text == "operator"), None)
        chain = _chain_before(region, operator if operator is not None else paren)
        key, member = _owner(chain, namespace_names)
        if (operator is not None and not member) or key in NOT_NAMES:
            return Chunk(path, None, "file", tokens, namespaces, header_tokens=region)
        if member and operator is not None:
            chain = chain + ["operator"]
        return Chunk(path, key, "member" if member else "function", tokens, namespaces, header_tokens=region,
                     chain=tuple(chain))
    chain = _chain_before(region, len(region))
    key, member = _owner(chain, namespace_names)
    if key is None:
        return Chunk(path, None, "file", tokens, namespaces, header_tokens=region)
    return Chunk(path, key, "member" if member else ("alias" if typedef else "variable"), tokens, namespaces,
                 header_tokens=region, chain=tuple(chain))


def _closing_brace(tokens: list[Token]) -> int:
    for i, token in enumerate(tokens):
        if token.text == "{":
            return balanced(tokens, i)
    return len(tokens)


def _class_qualified_chain(header: list[Token]) -> list[str]:
    chain: list[str] = []
    for i in range(1, len(header)):
        if header[i].kind == "id":
            if chain and header[i - 1].text != "::":
                chain = []
            chain.append(header[i].text)
        elif header[i].text != "::":
            if chain:
                break
    return chain


def _expects_semicolon(cur: list[Token]) -> bool:
    """Whether the ``{`` just closed was a class body or an initializer (a ``;`` follows)."""
    end = _top_level_index(cur, {"{", "="})
    if end < len(cur) and cur[end].text == "=":
        return True
    header, _ = _strip_prefix(cur[:end + 1])
    head = _class_header(header)
    return head is not None and head[4]


def parse_chunks(path: Path, tokens: list[Token], namespace_names: set[str] | None = None) -> tuple[list[Chunk], set[str]]:
    """Split ``tokens`` into namespace-scope chunks; returns the chunks and the namespace names seen."""
    names: set[str] = set(namespace_names or ()) | {"std"}
    seen: set[str] = set()
    chunks: list[Chunk] = []
    stack: list[tuple[str, ...]] = []
    cur: list[Token] = []
    n = len(tokens)

    def current_namespaces() -> tuple[str, ...]:
        return tuple(name for entry in stack for name in entry if name != "<extern>")

    def finish(macro: bool = False) -> None:
        nonlocal cur
        if cur and not all(t.kind == "id" and (is_all_caps(t.text) or t.text in SPECIFIERS) for t in cur):
            chunk = _analyse(path, cur, current_namespaces(), names, macro)
            if chunk is not None:
                chunks.append(chunk)
        cur = []

    i = 0
    while i < n:
        token = tokens[i]
        text = token.text
        if text == "}":
            finish()
            if stack:
                stack.pop()
            i += 1
            continue
        if text == "namespace" and not (cur and cur[-1].text == "using"):
            j = i + 1
            parts: list[str] = []
            while j < n and (tokens[j].kind == "id" or tokens[j].text == "::"):
                if tokens[j].kind == "id" and tokens[j].text != "inline":
                    parts.append(tokens[j].text)
                j += 1
            if j < n and tokens[j].text == "{":
                finish()
                stack.append(tuple(parts) if parts else ("",))
                names.update(parts)
                seen.update(parts)
                i = j + 1
                continue
        if text == "extern" and not cur and i + 2 < n and tokens[i + 1].kind == "str" and tokens[i + 2].text == "{":
            stack.append(("<extern>",))
            i += 3
            continue
        if text == ";" and not cur:
            i += 1
            continue
        if not cur and token.kind == "id" and is_all_caps(text) and i + 1 < n and tokens[i + 1].text == "(":
            end = balanced(tokens, i + 1)
            cur = list(tokens[i:end])
            if end < n and tokens[end].text == ";":
                cur.append(tokens[end])
                end += 1
            if end < n and tokens[end].text == "{":
                i = end
                continue
            finish(macro=True)
            i = end
            continue
        if text in ("(", "["):
            end = balanced(tokens, i)
            cur.extend(tokens[i:end])
            i = end
            continue
        if text == "{":
            end = balanced(tokens, i)
            semicolon = _expects_semicolon(cur + [token])
            cur.extend(tokens[i:end])
            i = end
            if not semicolon:
                finish()
            continue
        cur.append(token)
        i += 1
        if text == ";":
            finish()
    finish()
    return chunks, seen


# ----------------------------------------------------------------------------------------------------------------
# Files, libraries, classes
# ----------------------------------------------------------------------------------------------------------------


def iter_sources(root: Path, suffixes: tuple[str, ...] = SOURCE_SUFFIXES) -> list[Path]:
    """C++ sources under ``root``, never under a third-party directory."""
    if not root.is_dir():
        return []
    found = []
    for path in sorted(root.rglob("*")):
        if path.suffix not in suffixes or not path.is_file():
            continue
        parts = path.relative_to(root).parts
        if any(part in SKIP_DIRS or part.endswith("_autogen") for part in parts[:-1]):
            continue
        found.append(path)
    return found


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def library_of(path: Path, libs_dir: Path) -> str:
    """The library a file belongs to: the nearest directory with an ``add_library`` CMakeLists.txt."""
    base = libs_dir / "mne" if (libs_dir / "mne").is_dir() else libs_dir
    directory = path.parent
    while True:
        cmake = directory / "CMakeLists.txt"
        if cmake.is_file() and directory != libs_dir and "add_library" in _cmake_text(cmake):
            break
        if directory in (base, libs_dir) or directory.parent == directory:
            break
        directory = directory.parent
    try:
        return directory.relative_to(base).as_posix() or "."
    except ValueError:
        return directory.relative_to(libs_dir).as_posix() or "."


_CMAKE_CACHE: dict[Path, str] = {}


def _cmake_text(path: Path) -> str:
    if path not in _CMAKE_CACHE:
        _CMAKE_CACHE[path] = read_text(path)
    return _CMAKE_CACHE[path]


def relative(path: Path, root: Path) -> str:
    try:
        return path.relative_to(root).as_posix()
    except ValueError:
        return path.as_posix()


def parse_file(path: Path, namespace_names: set[str] | None = None) -> tuple[list[Chunk], list[Token], set[str]]:
    """Chunks, preprocessor identifiers and namespace names of one file."""
    tokens, pp_tokens = lex(read_text(path))
    chunks, seen = parse_chunks(path, tokens, namespace_names)
    return chunks, pp_tokens, seen


def classes_in_chunks(chunks: list[Chunk], header: str, library: str) -> list[ClassDecl]:
    """The namespace-scope class definitions of one header (hidden namespaces skipped, one per name)."""
    found: dict[str, ClassDecl] = {}
    for chunk in chunks:
        if chunk.kind != "class" or chunk.declared_class is None or chunk.hidden:
            continue
        name = chunk.declared_class
        if name not in found:
            kind = chunk.header_tokens[0].text if chunk.header_tokens else "class"
            if kind == "enum":
                kind = "enum class"
            found[name] = ClassDecl(name, header, chunk.start_line, library, kind)
    return list(found.values())


def collect_classes(libs_dir: Path = LIBS_DIR, root: Path = REPO_ROOT) -> list[ClassDecl]:
    """Every class, struct and enum class defined at namespace scope in a header under ``libs_dir``."""
    decls: list[ClassDecl] = []
    for path in iter_sources(libs_dir, HEADER_SUFFIXES):
        chunks, _, _ = parse_file(path)
        decls.extend(classes_in_chunks(chunks, relative(path, root), library_of(path, libs_dir)))
    return decls
