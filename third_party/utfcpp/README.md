# utfcpp, forked

A vendored copy of [utfcpp](https://github.com/nemtrif/utfcpp) with one patch, applied so that
Borland C++ 5.02 and Open Watcom 1.9 compile it.  It is here for one job: to be the UTF-8
floor under `jsonEscape()` in `src/net/json_extract.cpp`, so that no byte sequence which is
not well-formed UTF-8 ever reaches a provider.

    upstream   https://github.com/nemtrif/utfcpp
    version    v5.0.1
    commit     e8d9f678e249b8553a168c5b3656231745428a33  ("Release 5.0.1")
    license    MIT, unmodified -- the text is in LICENSE.utfcpp, and every file keeps its
               own copyright notice
    include    source/ as it is upstream, kept as include/ here, which is the usual name for
               it in a vendored C++ package and what the build files point at

The headers are upstream's, patched.  `atui-v5.0.1.patch` is the whole difference between
them and the release: 796 lines, of which about a third is the keyword rename described
below, and `tools/utfcpp_fork.py` is the script that produces it.

## Why a fork, when a fork is a thing to maintain

Because atui's problem is exactly the problem this library is the standard solution to, and
because the alternative was measured and lost.

The alternative was a 60-line local `isValid()` / `fixInvalid()` in `src/net/`.  It was
written, and it was differential-tested against utfcpp over 17,308,562 inputs: identical to
utfcpp on which inputs are valid, and different on 1.5% of the invalid ones, all of them on
one question -- whether to repair a truncated sequence as one replacement character (utfcpp:
the maximal valid prefix) or to swallow the whole attempted sequence.  That is not a bug in
either; it is a decision about a corner, and a program should not be making that decision
about bytes it received from a terminal in 1998 on its own.  The local version is shelved.

A fork carries a patch into every upstream release.  That is what `tools/utfcpp_fork.py` is
for: it anchors and counts every hunk and fails loudly when upstream has moved, so an
upgrade either applies or announces itself, and cannot half-apply.

## What the patch is

Two changes with no effect on what a compiler does, and one macro.

1. **`template <typename T>` → `template <class T>`**, everywhere.  Borland 5.02 answers
   "Type name expected" for the former.  They are the same construct; `class` is the
   original spelling and C++98 added `typename` as an alternative.  Nothing observable is
   renamed, which is why this is not behind the macro.

2. **Braces around `case internal::UTF8_OK:`** in the two repair loops.  Borland reports
   "Case bypasses initialization of a local variable" for the `for (iterator it = ...)` that
   the case starts with, as though `it` belonged to the switch.  It does not: a for-statement
   has its own scope, which is what C++98 says and what g++, clang and Watcom concluded.
   Braces say the same thing everywhere, so they go in unconditionally too.

3. **`UTF_CPP_ERA_STD`**, one macro, meaning "this standard library is from 1997".  A
   compiler that defines nothing gets upstream's code unchanged.  On the compilers that do,
   four things are hidden, each because a compiler refused it and not because a manual says
   it should:

   | hidden | who refused it, as measured |
   | --- | --- |
   | `std::iterator_traits` (8 uses, plus 4 literal `std::ptrdiff_t`) | Borland: "'ptrdiff_t' is not a member of 'std'" |
   | the `std::back_insert_iterator` overload of `utf8::internal::append` | Watcom: "overloaded function is ambiguous"; the ambiguity is real -- for that argument the generic overload is an exact match too |
   | the implementation overload of `internal::append`/`append16`, renamed behind a macro | Borland: "Body has already been defined for function 'utf8::internal::append(unsigned int,octet_iterator)'" -- that compiler identifies a function template by signature alone |
   | `utf8::append(cp, std::string&)` and the four `replace_invalid(std::string)` conveniences | Borland's `basic_string` has no `push_back`, and its `<iterator>` does not compile the instantiation -- from a definition the program never calls, so this is not avoidable by choosing a different entry point |

   There is no `#ifdef __BORLANDC__` anywhere in the fork, and no version test: the build
   files say which face of the library they need, which is the same seam
   `ATUI_HAVE_NETWORK` uses.

One hunk deliberately is not here: an `#include <stdint.h>`.  utfcpp v3.2.5 uses
`uint8_t`/`uint16_t`/`uint32_t` (29 and 31 of them) without including their header, and the
patch written from that finding carried the include forward into v5.0.1 -- where there are
zero such uses, because v5 renamed them to `utfchar8_t` &c.  Borland then refused the
include it did not need.  A hunk has to be re-measured against the version it is applied to,
not carried forward from the version that motivated it.

## What atui is allowed to ask of it

Two calls, one shape, in `src/net/json_extract.cpp`:

```cpp
utf8::is_valid(s.begin(), s.end());
utf8::replace_invalid(s.begin(), s.end(), appender);   // appender: an object that does s += c
```

The iterator-pair form with a hand-written appender rather than `std::back_inserter`, on
every compiler including the modern ones, so that there is one code path in the program
instead of one per toolchain.  The conveniences the era branch removes are conveniences: the
digest check below is what says the appender form produces the same string as they do.

## How it is verified

`tools/utf8_digest.cpp` prints one number for a set of cases: FNV-1a over what
`is_valid`/`replace_invalid` answered for every input of up to three bytes (every boundary a
lead byte, a continuation byte, a truncation or an overlong encoding can create) plus a
fixed-seed fuzz over longer ones.  The case generator is the program's own -- `rand()` gives
glibc and the Borland RTL different sequences from the same seed, and a fuzz two compilers do
not share proves nothing (measured: 68 cases of disagreement before the replacement).

    pristine C++98, fork C++98, fork C++98+ERA_STD, fork C++14, full run
        digest=11b94de3  cases=17308562  valid=2711862
    the same four, the era subset (UTP_STEP=16 UTP_FUZZ=40000)
        digest=10a7f4b0  cases=1158482   valid=187691
    Borland 5.02 (Win32, -3 -Od), fork + ERA_STD, the same subset
        digest=10a7f4b0  cases=1158482   valid=187691
    Open Watcom 1.9 (OS/2, -bt=os2 -5 -od -w3 -xs), fork + ERA_STD, the same subset
        digest=10a7f4b0  cases=1158482   valid=187691

One number, four configurations, three compilers thirty years apart, and the same subset on
the two era compilers because 17.3M cases through an unoptimized 1997 `std::string` does not
finish under Borland.  The subset is thinning, not different cases, and both the thinning and
the configuration are printed by the program so a comparison is only ever made between builds
that ran the same thing.

The same digests say the era branch costs nothing in behaviour, and Borland and Watcom both
refuse to compile the fork *without* it -- so it is not decoration either.

## Moving to a newer upstream

    git clone https://github.com/nemtrif/utfcpp /tmp/utfcpp && (cd /tmp/utfcpp && git checkout <tag>)
    python3 tools/utfcpp_fork.py /tmp/utfcpp/source /tmp/utfcpp-forked
    diff -r /tmp/utfcpp-forked third_party/utfcpp/include      # what changed
    # rebuild the digests on all four configurations and both era targets, then replace
    # include/, regenerate atui-v5.0.1.patch (diff -ruN a b), and update the table above

The script refuses to overwrite a non-empty directory, applies nothing until every anchor
matched its expected count, and audits the conditionals afterwards: a construct the era
branch must not see, left visible, is a compile error on Borland, and a construct hidden on
both branches is a feature the modern build lost without a sound.
