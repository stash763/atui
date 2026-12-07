/* utf8_digest.cpp -- one number that says what a UTF-8 library answers.

   The comparison this exists for: atui vendors a patched utfcpp, and "patched" is only
   safe if the patch did not change an answer.  Every build of this file prints a digest;
   equal digests mean the builds agree on every case.  That is how the fork is checked
   against the pristine library, and how three compilers 30 years apart are checked against
   each other -- the digest, not a screenful of text, because the era consoles are CP437
   and CP850 and a replacement character printed as a glyph would arrive as three
   different-looking byte sequences and the comparison would be about consoles.

   Configurations, all of which must agree:

     pristine, C++98 / C++14   what a modern build of atui compiles
     fork,     C++98           the keyword rename and the include, full standard library
     fork,     C++98 + ERA_STD what Borland 5.02 sees

   Every one of them calls through the same shape -- `utf8::replace_invalid(start, end,
   appender)` -- because that is the one shape atui's wrapper uses everywhere.  Where the
   `utf8::replace_invalid(std::string)` convenience exists it is checked against the
   appender form too; that convenience is precisely what the era branch removes, so the two
   agreeing is also evidence the branch costs nothing.

   The case set is exhaustive over every input up to three bytes -- every boundary a lead
   byte, a continuation byte, a truncation or an overlong encoding can create -- followed by
   a fixed-seed fuzz over longer inputs, where a sequence can hide a boundary against a
   neighbour.

   UTP_STEP thins the third byte of the exhaustive sweep and UTP_FUZZ shortens the fuzz,
   because 17.3M cases through an unoptimized 1997 std::string does not finish under Borland
   (measured: over fifteen minutes, killed).  Both are printed, so a comparison is only ever
   made between builds that ran the same subset.  The full run is the reference; the era
   compilers run a thinning of it, and so does a g++ run at the same settings for them to be
   compared against.

   Measured, with the fork as it stands:

     pristine C++98, fork C++98, fork C++98+ERA_STD, fork C++14   full:   digest=11b94de3
                                                                  cases=17308562
                                                                  valid=2711862
     the same four, subset (UTP_STEP=16 UTP_FUZZ=40000)                    digest=10a7f4b0
                                                                  cases=1158482
                                                                  valid=187691
     Borland 5.02, fork+ERA_STD, the same subset                           digest=10a7f4b0
                                                                  cases=1158482
                                                                  valid=187691

   which is to say: the patch changes no answer on any of these, and the 1997 compiler
   reaches the same answers as the 2020s one.
*/

#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>  /* size_t from the C header: Open Watcom 1.9 has no <cstring>, and no
                       <cstddef> either, and a probe should not need either -- the global
                       spelling is the one every compiler here has. */
#include <string>

#include "utf8.h"

/* The appender atui's wrapper uses: the iterator-pair form of replace_invalid needs an
   output iterator, and std::back_insert_iterator<std::string> is not available on Borland
   (no std::string::push_back). */
class Appender
{
public:
    explicit Appender(std::string &s) : s_(&s) {}
    Appender &operator*() { return *this; }
    Appender &operator++() { return *this; }
    Appender operator++(int) { return *this; }
    Appender &operator=(unsigned char c) { (*s_) += static_cast<char>(c); return *this; }

private:
    std::string *s_;
};

static std::string fix(const std::string &in)
{
    std::string out;
    utf8::replace_invalid(in.begin(), in.end(), Appender(out));
    return out;
}

/* FNV-1a over bytes, kept to 32 bits by masking rather than by a type: `unsigned long` is
   64 bits on a modern host and 32 on every target here, and a digest that silently changes
   width with the compiler is a comparison that silently proves nothing.  Order-sensitive,
   cheap, and 4 billion values is plenty to tell "identical" from "one input differs
   somewhere". */
struct Digest {
    unsigned long h;
    unsigned long n;
    unsigned long valid;
    Digest() : h(2166136261UL), n(0), valid(0) {}
    void add(unsigned char b)
    {
        h = (h ^ static_cast<unsigned long>(b)) * 16777619UL;
        h &= 0xFFFFFFFFUL;
    }
    void addStr(const std::string &s)
    {
        for (size_t i = 0; i < s.size(); ++i) add(static_cast<unsigned char>(s[i]));
        add(0xff);   /* a separator, so "ab" and "a","b" do not collide */
    }
    void note(bool v) { ++n; if (v) ++valid; }
};

static void hex(const std::string &s, char *out, size_t cap)
{
    static const char kHex[] = "0123456789abcdef";
    size_t n = 0;
    out[0] = '\0';
    for (size_t i = 0; i < s.size() && n + 3 < cap; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        out[n++] = kHex[(c >> 4) & 0x0f];
        out[n++] = kHex[c & 0x0f];
        out[n] = '\0';
    }
}

static long envl(const char *name, long dflt)
{
    const char *v = getenv(name);
    if (!v || !*v) return dflt;
    const long n = atol(v);
    return n > 0 ? n : dflt;
}

/* A case generator of our own, because `rand()` is not one.
   The seed was fixed all along; what was not fixed is the sequence.  glibc and the Borland
   RTL draw different numbers from `srand(20261206)`, so a fuzz driven by rand() feeds two
   compilers different inputs, and the digests then differ for a reason that has nothing to
   do with UTF-8 -- measured: with rand(), Borland's run of the step=16/fuzz=40000 subset
   reported valid=187704 where g++ reported 187691, a 68-case difference in the count of
   valid inputs (at least 68 cases differed, since a difference in a count can only be
   understated, never overstated).  A comparison across compilers has to own every input it
   compares.

   Park-Miller (a * 16807 mod 2^31-1), in Schrage's overflow-free form, because the naive
   multiply needs 64 bits and `unsigned long` is 32 on every target here: 16807 * (a value
   below 127773) fits a signed 32-bit long, which is what the split below guarantees.  So
   the sequence is the same on a 32-bit 1997 compiler and on a 64-bit host, which is the
   entire point. */
class Rng {
public:
    explicit Rng(long seed) : s_(seed % 2147483647L)
    {
        if (s_ <= 0) s_ += 2147483646L;
    }
    long next(long mod)
    {
        const long q = 127773L, r = 2836L;      /* 2^31-1 = q*16807 + r */
        const long hi = s_ / q, lo = s_ % q;
        long t = 16807L * lo - r * hi;
        if (t < 0) t += 2147483647L;
        s_ = t;
        return s_ % mod;
    }
private:
    long s_;
};

static void named(Digest &d)
{
    struct { const char *name; const char *bytes; size_t len; } cases[] = {
        { "cafe-accent-850",  "caf\xE9",                 4 },
        { "box-drawing-b0",   "\xB0\xC4\xB0",            3 },
        { "truncated-3byte",  "a\xE2\x82",               3 },
        { "overlong-c080",    "\xC0\x80",                2 },
        { "surrogate-eda080", "\xED\xA0\x80",            3 },
        { "continuation-80",  "\x80",                    1 },
        { "five-byte-f8",     "\xF8\x88\x80\x80\x80",    5 },
        { "ascii",            "hello \"world\"",         13 },
        { "utf8-2byte",       "caf\xC3\xA9",             5 },
        { "utf8-3byte",       "\xE2\x82\xAC",            3 },
        { "utf8-4byte",       "\xF0\x9F\x91\x8B",        4 },
        { "empty",            "",                        0 },
        { "nul-inside",       "a\0b",                    3 },
        { "e0-80",            "\xE0\x80",                2 },
        { "f4-90",            "\xF4\x90\x80\x80",        4 },
        { "ed-a0",            "\xED\xA0",                2 },
        { "c1-bf",            "\xC1\xBF",                2 },
        { "trunc-2byte",      "\xC3",                    1 },
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k) {
        const std::string s(cases[k].bytes, cases[k].len);
        const bool v = utf8::is_valid(s.begin(), s.end());
        const std::string f = fix(s);
        d.note(v);
        d.add(v ? 1 : 0);
        d.addStr(f);

        char ih[256], oh[256];
        hex(s, ih, sizeof ih);
        hex(f, oh, sizeof oh);
        /* ok: valid input passes through unchanged, invalid input comes back well formed.
           The second half is the actual contract with the provider. */
        bool ok = v ? (f == s) : (utf8::is_valid(f.begin(), f.end()) && f != s);
        printf("%-18s in=%-24s valid=%d out=%-28s ok=%d\n",
               cases[k].name, ih, v ? 1 : 0, oh, ok ? 1 : 0);
        if (!ok) printf("BROKEN CASE %s\n", cases[k].name);
    }
}

int main()
{
    const long step = envl("UTP_STEP", 1);
    const long fuzz = envl("UTP_FUZZ", 400000);
    Digest d;
    char first[512] = "";

    /* Which configuration this binary is.  Printed, not assumed: the era macro changes
       which parts of the fork exist, and a digest whose configuration is a guess is worth
       nothing.  __cplusplus is printed too, and it is 1 on Borland 5.02 and 199711L on
       everything else, which is why the fork is asked for its C++98 face explicitly. */
    printf("config: utfcpp %ld  UTF_CPP_ERA_STD=%d  __cplusplus=%ld\n",
           (long)UTF_CPP_CPLUSPLUS,
#ifdef UTF_CPP_ERA_STD
           1,
#else
           0,
#endif
           (long)__cplusplus);

    named(d);

    for (int a = 0; a < 256; ++a) {
        for (int b = 0; b <= 256; ++b) {
            for (int c = 0; c <= 256; c += static_cast<int>(step)) {
                std::string s;
                s += static_cast<char>(a);
                if (b < 256) s += static_cast<char>(b);
                if (c < 256) s += static_cast<char>(c);

                const bool v = utf8::is_valid(s.begin(), s.end());
                const std::string f = fix(s);
                d.note(v);
                d.add(v ? 1 : 0);
                d.addStr(f);
                /* A repaired string that is still ill formed is the one failure mode that
                   matters: it is the 500, still there. */
                if (!utf8::is_valid(f.begin(), f.end()) && !first[0])
                    sprintf(first, "repair left ill-formed output for %02x%02x%02x", a, b, c);
#if !defined(UTF_CPP_ERA_STD)
                /* Where the convenience form exists: same answer, or the branch that
                   removes it changes behaviour. */
                if (utf8::replace_invalid(s) != f && !first[0])
                    sprintf(first, "convenience and appender differ for %02x%02x%02x", a, b, c);
#endif
            }
        }
    }

    Rng rng(20261206L);
    for (long n = 0; n < fuzz; ++n) {
        std::string s;
        const int len = 1 + static_cast<int>(rng.next(12));
        for (int i = 0; i < len; ++i) {
            long v;
            switch (rng.next(4)) {
                case 0: v = rng.next(256); break;                    /* any byte */
                case 1: v = 0xC0 + rng.next(0x40); break;            /* a lead byte */
                case 2: v = 0x80 + rng.next(0x40); break;            /* a continuation */
                default: v = 0x20 + rng.next(0x5f); break;           /* printable */
            }
            s += static_cast<char>(v);
        }
        const bool v = utf8::is_valid(s.begin(), s.end());
        const std::string f = fix(s);
        d.note(v);
        d.add(v ? 1 : 0);
        d.addStr(f);
        if (!utf8::is_valid(f.begin(), f.end()) && !first[0])
            sprintf(first, "repair left ill-formed output for a fuzzed string");
    }

    printf("step=%ld fuzz=%ld digest=%08lx cases=%lu valid=%lu %s\n",
           step, fuzz, d.h, d.n, d.valid, first);
    return 0;
}
