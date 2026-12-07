#!/usr/bin/env python3
"""Applies atui's era-compiler patch to a pristine utfcpp tree, and verifies the result.

    tools/utfcpp_fork.py <pristine-source-dir> <forked-output-dir>

<pristine-source-dir> is utfcpp's own `source/` directory (the one containing utf8.h and
utf8/); at v5.0.1 it is what `git clone https://github.com/nemtrif/utfcpp && git checkout
v5.0.1` puts there.  The directory is copied, the copy is patched, and the patch is audited.
The fork itself lives at https://github.com/stash763/utfcpp, branch atui-5.0.1 (tag
atui-5.0.1-1), and atui builds it from there as the `utfcpp` submodule.  The account of why
each hunk exists and what was measured to show it is that branch's commit message; this file
is the machine-readable half of it, and the reason a fork is reproducible rather than a tree
someone edited.

Moving to a newer upstream is a new branch, not this patch carried forward: clone upstream at
the new tag, run this script against it into an empty directory, and `diff -ruN` the result
against `utfcpp/source/`.  A pattern that stopped matching fails loudly here, which is the
point; what it cannot detect is a hunk that still applies and no longer means anything, which
is why every hunk gets re-measured against the version it lands on (see the stdint.h story at
the end of this docstring).

Every replacement is anchored and counted.  A pattern that does not match exactly the
expected number of times is an error and the run fails: a silently skipped hunk is a fork
that differs from its description without saying so, which is the one failure mode a script
like this has.

Two unconditional changes, because nothing about them can alter what a compiler does:

  1. `template <typename T>` -> `template <class T>`
     Borland 5.02 answers "Type name expected" for the first and accepts the second.  They
     are the same construct -- `class` is the original spelling and `typename` was added for
     it by C++98 -- so this renames nothing a program can observe.  (`typename` as a
     qualified-name disambiguator is accepted by Borland and is left alone, so the hits are
     only template parameter lists.)

  2. Braces around `case internal::UTF8_OK:` in the two repair loops.  Borland reports
     "Case bypasses initialization of a local variable" for the `for (iterator it = ...)`
     the case begins with, as though `it` were in the switch's scope.  It is not: a
     for-statement has its own scope, which is what C++98 says and what g++, clang and
     Watcom all concluded.  The braces make Borland agree without meaning anything else.

One conditional block set, under a single macro `UTF_CPP_ERA_STD` that atui defines only for
the compilers that need it -- Open Watcom 1.9 and Borland 5.02, both by measurement, and
neither by a compiler-name test in the library.  It means one thing ("this standard library
is from 1997") and it avoids exactly four things, each measured:

  * `std::iterator_traits`: not in Borland's <iterator>.
  * `std::back_insert_iterator<std::string>`, and the three std::string conveniences built
    on it: Borland's basic_string has no push_back() for it to call, and Borland's own
    <iterator> fails to compile when that instantiation is attempted -- including from a
    definition the program never calls, which is what makes this unavoidable rather than
    a matter of which entry point atui happens to use.
  * `utf8::internal::append`'s back_insert_iterator overload, and the two-parameter
    implementation beside the one-parameter generic overload: neither Borland nor Watcom can
    resolve them (Watcom: "overloaded function is ambiguous"; Borland: "Body has already
    been defined for function 'utf8::internal::append(unsigned int,octet_iterator)'").
    The ambiguity is real, not a quirk: for a back_insert_iterator argument the generic
    template is an exact match too.
  * `std::ptrdiff_t`, which needs a header neither compiler is given here.

A compiler that defines nothing compiles upstream's code unchanged, and the whole point of
that is verified elsewhere and independently: the digest in tools/utf8_digest.cpp prints the
same number for pristine, forked and forked+ERA_STD under g++ (C++98 and C++14), and the same
number again under Borland 5.02 and Open Watcom 1.9 running the subset they can finish.

One thing this script does NOT carry, because it turned out not to belong to this version of
the library: an `#include <stdint.h>`.  An earlier round condemned utfcpp v3.2.5 for using
uint8_t/uint16_t/uint32_t (29 and 31 of them in core.h and checked.h) without including
their header, and the patch written from that finding carried the include into v5.0.1 --
where there are zero such uses, because v5 renamed them to utfchar8_t/utfchar16_t/
utfchar32_t.  Borland then refused the include it did not need ("Unable to open include file
'stdint.h'", measured).  Every hunk in a fork has to be re-measured against the version it
is applied to, not carried forward from the version that motivated it.
"""
import os
import re
import shutil
import sys

fails = []

ERA = "UTF_CPP_ERA_STD"

HEADERS = ("utf8.h",
           os.path.join("utf8", "core.h"),
           os.path.join("utf8", "checked.h"),
           os.path.join("utf8", "unchecked.h"),
           os.path.join("utf8", "cpp11.h"),
           os.path.join("utf8", "cpp17.h"),
           os.path.join("utf8", "cpp20.h"))

# The macros the era branch needs, defined once in core.h, which both implementation headers
# include.  Kept as one block so there is one place to read and one place to get wrong.
ERA_MACROS = """
// atui: a signed type that can hold the distance between two iterators, spelled so that a
// 1997 standard library compiles the handful of places that need one.
//
// std::ptrdiff_t is the right answer on any of them, but it needs a header to be named by,
// and Borland 5.02 has no <cstddef> of its own -- atui's compat directory supplies one for
// the program, and a library copied into the program should not depend on that for a type
// used only as a loop counter and a typedef no atui code reads.  `long` is signed, at least
// 32 bits on every compiler here, and needs nothing.  For the iterator types these functions
// actually accept -- the standard container iterators -- it is the same type
// std::iterator_traits would have answered.  A 2 GB string is not a thing this program does.
#if defined(UTF_CPP_ERA_STD)
#  define UTF_CPP_PTRDIFF long
#else
#  define UTF_CPP_PTRDIFF std::ptrdiff_t
#endif

// atui: `difference_type` of an iterator, spelled so that a 1997 standard library without
// std::iterator_traits can compile the helpers that ask for one.
#if defined(UTF_CPP_ERA_STD)
#  define UTF_CPP_DIFF_TYPE(iter) UTF_CPP_PTRDIFF
#else
#  define UTF_CPP_DIFF_TYPE(iter) typename std::iterator_traits<iter>::difference_type
#endif

// atui: the name of utf8::internal::append / append16's two-parameter implementation.  On a
// 1997 compiler it needs a name of its own, because that compiler cannot tell it apart from
// the one-parameter generic overload beside it; see the call sites.
#if defined(UTF_CPP_ERA_STD)
#  define UTF_CPP_INTERNAL_APPEND     utf8_internal_append_impl
#  define UTF_CPP_INTERNAL_APPEND16   utf8_internal_append16_impl
#else
#  define UTF_CPP_INTERNAL_APPEND     append
#  define UTF_CPP_INTERNAL_APPEND16   append16
#endif

"""


def sub(path, old, new, count, note):
    """Replace `old` with `new` in path, insisting on exactly `count` occurrences."""
    with open(path) as f:
        text = f.read()
    n = text.count(old)
    if n != count:
        fails.append("%s: expected %d occurrence(s), found %d -- %s\n    pattern: %s"
                     % (path, count, n, note, old.replace("\n", "\n    ")[:200]))
        return
    with open(path, "w") as f:
        f.write(text.replace(old, new))


def keyword_pass(root):
    """`template <typename X>` -> `template <class X>`, template parameter lists only."""
    for name in HEADERS:
        path = os.path.join(root, name)
        if not os.path.exists(path):
            continue
        out = []
        with open(path) as f:
            for line in f.read().split("\n"):
                if re.match(r"^\s*template\s*<", line):
                    line = re.sub(r"\btypename\b", "class", line)
                out.append(line)
        with open(path, "w") as f:
            f.write("\n".join(out))


def patch(root):
    core = os.path.join(root, "utf8", "core.h")
    checked = os.path.join(root, "utf8", "checked.h")
    unchecked = os.path.join(root, "utf8", "unchecked.h")
    for p in (core, checked, unchecked):
        if not os.path.exists(p):
            print("not a utfcpp source tree: %s" % p)
            return 2

    # 1. the keyword.
    keyword_pass(root)

    # 2. internal::append's back_insert_iterator overload.
    sub(core,
        """    // Hopefully, most common case: the caller uses back_inserter
    // i.e. append(cp, std::back_inserter(str));
    template<class container_type>
    std::back_insert_iterator<container_type> append
            (utfchar32_t cp, std::back_insert_iterator<container_type> result) {
        return append<std::back_insert_iterator<container_type>,
            typename container_type::value_type>(cp, result);
    }
""",
        """#if defined(UTF_CPP_ERA_STD)
    // atui: not offered on a 1997 standard library.  Borland's basic_string has no
    // push_back() for back_insert_iterator to call, and Borland and Watcom alike cannot
    // choose between this overload and the generic one below -- the ambiguity is real, not
    // a quirk: for a back_insert_iterator argument the generic template is an exact match
    // as well.  Callers that pass an appender are unaffected; they land on the generic
    // overload, which is the shape atui uses (see src/net/json_extract.cpp).
#else
    // Hopefully, most common case: the caller uses back_inserter
    // i.e. append(cp, std::back_inserter(str));
    template<class container_type>
    std::back_insert_iterator<container_type> append
            (utfchar32_t cp, std::back_insert_iterator<container_type> result) {
        return append<std::back_insert_iterator<container_type>,
            typename container_type::value_type>(cp, result);
    }
#endif
""",
        1, "internal::append back_insert_iterator overload")

    # 3. the one value_type; it is used only for a size assertion and two casts.
    sub(core,
        """        // Make sure the iterator dereferences a large enough type
        typedef typename std::iterator_traits<word_iterator>::value_type word_type;
""",
        """        // Make sure the iterator dereferences a large enough type
#if defined(UTF_CPP_ERA_STD)
        // atui: no std::iterator_traits on Borland.  utfchar16_t is what every caller of
        // this UTF-16 API iterates over; the type is used only for the assertion and the
        // casts below.
        typedef utfchar16_t word_type;
#else
        typedef typename std::iterator_traits<word_iterator>::value_type word_type;
#endif
""",
        1, "validate_next16 value_type")

    # 4. the macros, defined once, before the namespace opens.
    sub(core,
        """#endif // C++ 11 or later


namespace utf8
{
""",
        """#endif // C++ 11 or later

%s
namespace utf8
{
""" % ERA_MACROS,
        1, "era macro definitions")

    # 5. the implementation of append()/append16() gets a name of its own on a compiler that
    # cannot tell it from the generic overload: five sites, two definitions and the three
    # calls that name it.  Everywhere else the macro expands to `append`, so upstream's text
    # stands and a modern compiler sees nothing new.
    sub(core,
        """    template <class octet_iterator, class octet_type>
    octet_iterator append(utfchar32_t cp, octet_iterator result) {
""",
        """    template <class octet_iterator, class octet_type>
    octet_iterator UTF_CPP_INTERNAL_APPEND(utfchar32_t cp, octet_iterator result) {
""",
        1, "append implementation declaration")

    sub(core,
        """    inline char* append(utfchar32_t cp, char* result) {
        return append<char*, char>(cp, result);
    }
""",
        """    inline char* append(utfchar32_t cp, char* result) {
        return UTF_CPP_INTERNAL_APPEND<char*, char>(cp, result);
    }
""",
        1, "append<char*,char> call")

    sub(core,
        """    template <class octet_iterator>
    octet_iterator append(utfchar32_t cp, octet_iterator result) {
        return append<octet_iterator, utfchar8_t>(cp, result);
    }
""",
        """    template <class octet_iterator>
    octet_iterator append(utfchar32_t cp, octet_iterator result) {
        return UTF_CPP_INTERNAL_APPEND<octet_iterator, utfchar8_t>(cp, result);
    }
""",
        1, "generic append's call to the implementation")

    sub(core,
        """    template <class word_iterator, class word_type>
    word_iterator append16(utfchar32_t cp, word_iterator result) {
""",
        """    template <class word_iterator, class word_type>
    word_iterator UTF_CPP_INTERNAL_APPEND16(utfchar32_t cp, word_iterator result) {
""",
        1, "append16 implementation declaration")

    sub(core,
        """    template <class word_iterator>
    word_iterator append16(utfchar32_t cp, word_iterator result) {
        return append16<word_iterator, utfchar16_t>(cp, result);
    }
""",
        """    template <class word_iterator>
    word_iterator append16(utfchar32_t cp, word_iterator result) {
        return UTF_CPP_INTERNAL_APPEND16<word_iterator, utfchar16_t>(cp, result);
    }
""",
        1, "generic append16's call to the implementation")

    # 6. the difference_type uses, and the literal std::ptrdiff_t of the iterator adapters.
    for path, ptrdiffs in ((checked, 2), (unchecked, 2)):
        with open(path) as f:
            text = f.read()
        found = re.findall(r"typename std::iterator_traits<(\w+)>::difference_type", text)
        if len(found) != 4 or set(found) not in ({"octet_iterator"},
                                                 {"word_iterator", "octet_iterator"}):
            fails.append("%s: expected 4 difference_type uses, found %d %s"
                         % (path, len(found), sorted(set(found))))
            continue
        text = re.sub(r"typename std::iterator_traits<(\w+)>::difference_type",
                      lambda m: "UTF_CPP_DIFF_TYPE(%s)" % m.group(1),
                      text)
        n = text.count("typedef std::ptrdiff_t difference_type;")
        if n != ptrdiffs:
            fails.append("%s: expected %d literal std::ptrdiff_t adapters, found %d"
                         % (path, ptrdiffs, n))
            continue
        text = text.replace("typedef std::ptrdiff_t difference_type;",
                            "typedef UTF_CPP_PTRDIFF difference_type;")
        with open(path, "w") as f:
            f.write(text)

    # 7. the std::string conveniences, all of them built on std::back_inserter.  The
    # unchecked pair matter as much as the checked ones: on Borland a definition is enough
    # to instantiate, so a program that never calls them still failed on them.
    sub(checked,
        """    inline void append(utfchar32_t cp, std::string& s)
    {
        append(cp, std::back_inserter(s));
    }
""",
        """#if defined(UTF_CPP_ERA_STD)
    // atui: not offered on a 1997 standard library -- see internal::append.  Appending one
    // code point to a std::string is `utf8::append(cp, std::back_inserter(s))` on a modern
    // one; atui never appends a single code point, it validates and repairs whole strings,
    // so it has no opinion about which of the two this is.
#else
    inline void append(utfchar32_t cp, std::string& s)
    {
        append(cp, std::back_inserter(s));
    }
#endif
""",
        1, "append(cp, std::string&)")

    sub(checked,
        """    inline std::string replace_invalid(const std::string& s, utfchar32_t replacement)
    {
        std::string result;
        replace_invalid(s.begin(), s.end(), std::back_inserter(result), replacement);
        return result;
    }

    inline std::string replace_invalid(const std::string& s)
    {
        std::string result;
        replace_invalid(s.begin(), s.end(), std::back_inserter(result));
        return result;
    }
""",
        """#if defined(UTF_CPP_ERA_STD)
    // atui: not offered on a 1997 standard library -- see internal::append.  What is left
    // below is the iterator-pair form, and an appender is any object with `s += c`
    // semantics: that is what atui passes (see src/net/json_extract.cpp), and the digest
    // check says it produces the same string as the convenience does here.
#else
    inline std::string replace_invalid(const std::string& s, utfchar32_t replacement)
    {
        std::string result;
        replace_invalid(s.begin(), s.end(), std::back_inserter(result), replacement);
        return result;
    }

    inline std::string replace_invalid(const std::string& s)
    {
        std::string result;
        replace_invalid(s.begin(), s.end(), std::back_inserter(result));
        return result;
    }
#endif
""",
        1, "replace_invalid(std::string) conveniences")

    sub(unchecked,
        """        inline std::string replace_invalid(const std::string& s, utfchar32_t replacement)
        {
            std::string result;
            replace_invalid(s.begin(), s.end(), std::back_inserter(result), replacement);
            return result;
        }

        inline std::string replace_invalid(const std::string& s)
        {
            std::string result;
            replace_invalid(s.begin(), s.end(), std::back_inserter(result));
            return result;
        }
""",
        """#if defined(UTF_CPP_ERA_STD)
        // atui: not offered on a 1997 standard library -- see the checked twin of this pair,
        // and internal::append.
#else
        inline std::string replace_invalid(const std::string& s, utfchar32_t replacement)
        {
            std::string result;
            replace_invalid(s.begin(), s.end(), std::back_inserter(result), replacement);
            return result;
        }

        inline std::string replace_invalid(const std::string& s)
        {
            std::string result;
            replace_invalid(s.begin(), s.end(), std::back_inserter(result));
            return result;
        }
#endif
""",
        1, "unchecked replace_invalid(std::string) conveniences")

    # 8. the case body, unconditionally braced -- see the module docstring.
    for path, n in ((checked, 16), (unchecked, 20)):
        i = " " * n
        old = ("case internal::UTF8_OK :\n"
               + i + "    for (octet_iterator it = sequence_start; it != start; ++it)\n"
               + i + "        *out++ = *it;\n"
               + i + "    break;\n")
        new = ("case internal::UTF8_OK :\n"
               + i + "{\n"
               + i + "    // atui: the braces are for Borland 5.02, which reports\n"
               + i + "    // \"Case bypasses initialization of a local variable\" here -- as\n"
               + i + "    // though `it` below were in the switch's scope.  It is not: a\n"
               + i + "    // for-statement has its own scope, which is what C++98 says and\n"
               + i + "    // what every other compiler here concluded.  Braces mean the same\n"
               + i + "    // thing everywhere, so they go in unconditionally rather than\n"
               + i + "    // behind the era macro.\n"
               + i + "    for (octet_iterator it = sequence_start; it != start; ++it)\n"
               + i + "        *out++ = *it;\n"
               + i + "    break;\n"
               + i + "}\n")
        sub(path, old, new, 1, "UTF8_OK case body braces")

    return 0


def audit(root):
    """Nothing the era branch must not see may be visible to it, and vice versa.

    A construct the patch is meant to hide, left visible, is a compile error on Borland.  A
    construct hidden on both branches is a feature the modern build lost without a sound.
    Both are worth checking rather than reading the diff for.

    Three files are audited: core.h, checked.h, unchecked.h.  cpp11.h, cpp17.h and cpp20.h
    are full of std::back_inserter and are correctly left alone, because upstream includes
    them only behind `UTF_CPP_CPLUSPLUS >= 201103L` -- which is false on both era compilers,
    whose __cplusplus is 1 (measured on Open Watcom 1.9 and Borland 5.02 alike).  An earlier
    version of this audit swept every header and reported 25 of those lines: right warning,
    wrong file, and the reason it is wrong is worth writing down rather than working out
    again.  Measured proof that they are out of the compile: the digest program, which
    includes utf8.h, compiles clean on both era compilers.
    """
    problems = []
    for name in (os.path.join("utf8", "core.h"),
                 os.path.join("utf8", "checked.h"),
                 os.path.join("utf8", "unchecked.h")):
        path = os.path.join(root, name)
        if not os.path.exists(path):
            continue
        # A stack of (hidden_from_era, line) per open conditional.  `#if defined(ERA)` is the
        # era's own branch and hides nothing -- its #else does, and the flip on `#else` is
        # what turns it into that.  `#ifndef ERA` / `#if !defined(ERA)` is modern-only, so it
        # hides.
        stack = []
        with open(path) as f:
            for no, line in enumerate(f, 1):
                s = line.strip()
                m = re.match(r"#\s*(if|ifdef|ifndef)\b(.*)", s)
                if m:
                    kind, cond = m.group(1), m.group(2)
                    modern_only = (
                        (kind == "ifndef" and re.match(r"\s*" + ERA + r"\b", cond)) or
                        (kind == "if" and re.search(r"!\s*defined\s*\(?\s*" + ERA, cond)))
                    stack.append([bool(modern_only), no])
                    continue
                if re.match(r"#\s*else\b", s):
                    if stack:
                        stack[-1][0] = not stack[-1][0]
                    continue
                if re.match(r"#\s*endif\b", s):
                    if stack:
                        stack.pop()
                    continue
                if s.startswith("//") or s.startswith("/*"):
                    continue
                hidden = any(h for h, _ in stack)
                for what, pat in (("back_inserter", r"\bback_inserter\b"),
                                  ("iterator_traits", r"\biterator_traits\b")):
                    if re.search(pat, s) and not hidden:
                        problems.append("%s:%d: %s is visible to the era branch: %s"
                                        % (path, no, what, s[:100]))
    return problems


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    src, dst = argv[1], argv[2]
    if not os.path.isdir(src):
        print("no such directory: %s" % src)
        return 2
    if os.path.exists(dst) and os.listdir(dst):
        print("%s exists and is not empty: refusing to overwrite a vendored tree" % dst)
        return 2

    shutil.copytree(src, dst)
    rc = patch(dst)
    if rc:
        return rc
    problems = audit(dst)
    for p in fails:
        print("  patch: " + p)
    for p in problems:
        print("  audit: " + p)
    if fails or problems:
        print("PATCH FAILED (%d patch, %d audit)" % (len(fails), len(problems)))
        return 1
    print("patched %s -> %s, all hunks matched, guards audited clean" % (src, dst))
    print("to see what a fork would change: diff -ruN utfcpp/source %s" % dst)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
