// Implementation of the permission policy. See permissions.h.
//
// Two rules hold this file together. First: anything that cannot be settled with
// facts is asked about, never allowed. Second: the checks here are the boundary
// and the permission agent is only evidence handed to them - so an agent that is
// hostile, confused or unreachable can widen what reaches the user and nothing
// more.
#include "permissions.h"

#include "core/clock.h"       // utcBreakdown: Watcom has no gmtime_r
#include "core/journal.h"
#include "core/paths.h"
#include "core/strutil.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#if defined(__OS2__)
// Watcom on OS/2 has no <unistd.h> (measured: the compiler cannot open it).
// getcwd( char *, int ) is in <direct.h>, and struct stat is where it always was.
#include <direct.h>
#include <sys/stat.h>
#include <sys/types.h>
#elif !defined(_WIN32)
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#else
#include <direct.h>
#include <sys/stat.h>
#endif

#if defined(_WIN32)
// For the reparse-point resolution in resolvePath(): open the path and ask the
// handle what it turned out to be.  Lean, and without min/max -- they are
// function-like macros that eat `std::max` in any header that comes after, and this
// file includes <algorithm>.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The one call this file makes that is newer than the Windows it has to start on:
// resolved by name, so `GetFinalPathNameByHandleA` never reaches the import table.
// See that file for why a call behind a successful link is not a safe call.
#include "core/winlate.h"
#endif

namespace atui {
namespace tools {

namespace {

// --- small string helpers ------------------------------------------------------

std::string trimmed( const std::string &s )
{
    const std::size_t a = s.find_first_not_of( " \t\r\n" );
    if( a == std::string::npos ) return std::string();
    const std::size_t b = s.find_last_not_of( " \t\r\n" );
    return s.substr( a, b - a + 1 );
}

std::string lowered( const std::string &s )
{
    std::string o( s );
    for( std::size_t i = 0; i < o.size(); ++i )
        o[i] = (char) std::tolower( (unsigned char) o[i] );
    return o;
}

// The home directory, however this platform chose to spell it: POSIX exports
// HOME, Windows sets USERPROFILE and usually not HOME, and a policy that cannot
// find the home directory cannot keep a command out of it either.
const char *homeDir()
{
    const char *h = std::getenv( "HOME" );
    if( h && h[0] ) return h;
    h = std::getenv( "USERPROFILE" );
    return ( h && h[0] ) ? h : "";
}

bool isSeparator( char c ) { return c == '/' || c == '\\'; }

// Whether `path` contains a shell variable reference - `$VAR`, `${VAR}` or the
// DOS `%VAR%` form - whose value this process does not have. Checked after the
// handful of home-directory variables have been expanded, so what is left really
// is unknown rather than merely unfashionable to resolve.
bool dependsOnAVariable( const std::string &path )
{
    for( std::size_t i = 0; i + 1 < path.size(); ++i )
    {
        if( path[i] == '$' &&
            ( std::isalpha( (unsigned char) path[i + 1] ) ||
              path[i + 1] == '_' || path[i + 1] == '{' ) )
            return true;
        if( path[i] == '%' )
        {
            const std::size_t close = path.find( '%', i + 1 );
            if( close != std::string::npos && close > i + 1 ) return true;
        }
    }
    return false;
}

// No trailing slash, so "root + '/' + x" and the prefix comparisons below are
// unambiguous. A root of "/" keeps its slash - rootTooBroad() is what handles it.
std::string stripTrailingSlash( std::string p )
{
    while( p.size() > 1 && isSeparator( p[p.size() - 1] ) ) core::eraseFrom( p, p.size() - 1 );
    return p;
}

// --- paths ---------------------------------------------------------------------

// Collapses ".", ".." and doubled separators textually, for the part of a path
// that does not exist yet and so cannot be consulted. Either separator splits a
// component, on every platform: `C:\a\..\b` has to collapse or containment is
// decided on a string that does not name the file the write would go to. The
// anchor - a drive, or a network share - is kept, and `..` cannot walk out of it.
std::string normalizePath( const std::string &path )
{
    const std::string anchor = atui::core::pathAnchor( path );
    const bool rooted = !anchor.empty();
    std::vector< std::string > parts;

    std::string::size_type a = anchor.size();
    while( a <= path.size() )
    {
        std::string::size_type b = path.find_first_of( "/\\", a );
        if( b == std::string::npos ) b = path.size();
        const std::string part = path.substr( a, b - a );
        if( part == ".." )
        {
            if( !parts.empty() && parts.back() != ".." ) parts.pop_back();
            else if( !rooted ) parts.push_back( ".." );
            // ".." above a root - of either kind - is simply that root.
        }
        else if( !part.empty() && part != "." )
            parts.push_back( part );

        if( b == path.size() ) break;
        a = b + 1;
    }

    // Rebuilt with forward slashes throughout, which every platform atui opens a
    // file on also accepts, so the comparison against the root is between two
    // paths in the same notation rather than two spellings of them. The first
    // component is attached without a separator only where the anchor is a bare
    // drive - `C:file` means somewhere else entirely and has to stay that way.
    const bool bareDrive = ( anchor.size() == 2 && anchor[1] == ':' );
    const bool needsSeparator = ( !anchor.empty() && !bareDrive &&
                                  anchor[anchor.size() - 1] != '/' );
    std::string out = anchor;
    for( std::size_t i = 0; i < parts.size(); ++i )
    {
        if( i || needsSeparator ) out += "/";
        out += parts[i];
    }
    if( parts.empty() && out.empty() ) out = ".";
    return out;
}

#if defined(_WIN32)

// The `\\?\` form the handle API answers in is a namespace marker, not part of the
// path: it means "do not parse this any further", which is precisely wrong for a
// string atui compares against another path and prints to a person.  `\\?\UNC\` is
// the same object as a share, and atui spells a share the way `pathAnchor()` does.
std::string fromFinalPathForm( const std::string &native )
{
    std::string s;
    if( core::startsWith( native, "\\\\?\\UNC\\" ) )
        s = "//" + native.substr( 8 );
    else if( core::startsWith( native, "\\\\?\\" ) )
        s = native.substr( 4 );
    else
        s = native;
    for( std::size_t i = 0; i < s.size(); ++i )
        if( s[i] == '\\' ) s[i] = '/';
    return s;
}

// What the object at `path` really is, with reparse points followed, in atui's
// internal form -- false when nothing could be asked.  Opening for no access asks
// for metadata only, which is all containment needs and still works on a file the
// user may not read.
bool finalPathOf( const std::string &path, std::string &out )
{
#if defined( __BORLANDC__ )
    // GetFinalPathNameByHandle is Windows Vista, and the era build runs on the
    // systems before it -- so this is not a header the era build is missing a
    // declaration in, it is an operating system that does not have the call.
    // (BC5's headers do not name it either: "Call to undefined function
    // 'GetFinalPathNameByHandleA'".)  Returning false is the answer the callers
    // are built for: `resolveReparsePoints` gives up and `resolvePath` falls back
    // to the normalised path, which is what happens on every Windows that cannot
    // answer, and the limit it implies -- a junction on the way to the project is
    // not seen through -- is the pre-Vista reality, not a hole in this file.
    //
    // Open Watcom used to take the branch below and, with it, the promise: v2
    // names the call behind `_WIN32_WINNT >= 0x0600`, the OW build passed that
    // WINVER, and the image said "Vista or later" in its import table -- which
    // Windows 2000 read as its answer, in a dialog naming the function, on
    // 2026-12-15.  The branch below now resolves the call by name, so the promise
    // is the system's and not the header's: Vista and on get real reparse
    // resolution, and everything before it gets the same answer as the era build.
    (void) path;
    (void) out;
    return false;
#else
    // Asked for before anything is opened: on a Windows older than Vista there is
    // nothing to ask, and the handle would be opened only to find that out.
    typedef atui::core::late::GetFinalPathNameByHandleFn FinalPathNameByHandle;
    static void* slot = 0;
    FinalPathNameByHandle finalPath =
        (FinalPathNameByHandle) atui::core::late::cached( slot,
                                                          "GetFinalPathNameByHandleA" );
    if( finalPath == 0 )
        return false;         // the pre-Vista answer, and the callers are built for it

    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h = ::CreateFileA( path.c_str(), 0, share, 0, OPEN_EXISTING, 0, 0 );
    if( h == INVALID_HANDLE_VALUE )
    {
        // A directory cannot be opened by name without saying that is what it is,
        // and the spelling does not tell you: `C:\proj\link` is a directory with no
        // trailing separator.  So ask twice rather than guess once.
        h = ::CreateFileA( path.c_str(), 0, share, 0, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, 0 );
        if( h == INVALID_HANDLE_VALUE ) return false;
    }
    char buf[ 4096 ];
    // dwFlags 0 is VOLUME_NAME_DOS with no FileOpenName normalization: the drive
    // letter form, which is what fromFinalPathForm() strips the `\\?\` of.
    const DWORD n = finalPath( h, buf, sizeof buf, 0 );
    ::CloseHandle( h );
    if( n == 0 || n >= sizeof buf ) return false;
    out = fromFinalPathForm( std::string( buf, n ) );
    return !out.empty();
#endif
}

// `path` with every reparse point followed for as much of it as exists and the rest
// appended unchanged -- the same contract as the realpath walk below, because
// creating a file is a write like any other and a path whose leaf is not there yet
// still has to be placed inside or outside the tree.
bool resolveReparsePoints( const std::string &path, std::string &out )
{
    std::string rest;
    std::string head = path;
    for( ;; )
    {
        std::string ask = head;
        // `C:` alone is not a location: it means "drive C, at wherever this process's
        // working directory on drive C happens to be", which is somewhere else.  The
        // root of the drive is `C:/`, and that is what is worth asking about.
        if( ask.size() == 2 && ask[1] == ':' ) ask += "/";

        std::string got;
        if( finalPathOf( ask, got ) )
        {
            if( !rest.empty() )
            {
                if( got[got.size() - 1] != '/' ) got += "/";
                got += rest;
            }
            out = got;
            return true;
        }

        const std::string::size_type sep = head.find_last_of( "/\\" );
        if( sep == std::string::npos ) return false;
        const std::string part = head.substr( sep + 1 );
        if( !part.empty() ) rest = rest.empty() ? part : part + "/" + rest;
        core::eraseFrom( head, sep );
        if( head.empty() ) return false;
    }
}

#endif // _WIN32

// Resolves symlinks for as much of `absolute` as exists and appends the rest
// unchanged: creating a file is a write like any other, so a path that does not
// exist yet still has to be placed inside or outside the tree.
//
// On Windows the class to look through is a reparse point, which is what both a
// symbolic link and a junction is, and it is the junction that makes this a hole
// rather than a limitation: `mklink /J` needs no privilege and no developer mode, so
// an escape from the project tree is something a person can create on a stock
// install with the tools that ship with it.  Measured (probe_links.cpp): the handle
// API sees through both kinds, including through a junction to a file inside it, and
// does not see a hard link -- correctly, since a hard link has no other place it
// really is, and realpath is exactly as blind about one.
//
// What is not resolved is a share (`\\server\share`), and that is not an oversight:
// an anchor has to match the root's before a path can be inside it, so a share is
// already outside as far as containment is concerned, and opening one is the way to
// make the policy wait on a server that is not answering while it is deciding
// whether to ask a person a question.  The same reasoning keeps a drive that is
// really a map to a dead server in the limit column: reading a path there hangs
// wherever atui asks about it, which is recorded in PERMISSIONS.md rather than
// pretended away.
std::string resolvePath( const std::string &absolute )
{
#if defined(_WIN32)
    // A drive with a separator after it (`C:/...` after normalising) is the case
    // that can hide a reparse point on the way to the project.  A bare `C:` is not a
    // location at all and is left as normalisePath() left it, and a share for the
    // reason above.
    const std::string anchor = atui::core::pathAnchor( absolute );
    if( anchor.size() > 2 && anchor[1] == ':' )
    {
        std::string resolved;
        if( resolveReparsePoints( absolute, resolved ) ) return resolved;
    }
    return normalizePath( absolute );
#else
    // Only a path anchored at "/" can be asked of realpath, and a drive or a share
    // is anything else. Trying it is worse than useless: the search for a part of
    // the path that exists walks up to `/` and re-roots there, which turns
    // `\\srv\share\x` into a local directory called `/srv/share/x`.
    if( atui::core::pathAnchor( absolute ) != "/" )
        return normalizePath( absolute );

#if defined(__OS2__)
    // No realpath in Watcom's C library, and nothing to resolve with: FAT and
    // HPFS have no symbolic links.  Normalising "." and ".." is the whole of what
    // is true here, which is the same answer the Windows branch gives.
    return normalizePath( absolute );
#else
    char buf[ 4096 ];
    if( ::realpath( absolute.c_str(), buf ) ) return std::string( buf );

    std::string rest;
    std::string head = absolute;
    for( ;; )
    {
        const std::string::size_type slash = head.find_last_of( '/' );
        if( slash == std::string::npos ) break;
        const std::string part = head.substr( slash + 1 );
        if( !part.empty() ) rest = rest.empty() ? part : part + "/" + rest;
        head = head.substr( 0, slash );
        if( head.empty() ) head = "/";
        if( ::realpath( head.c_str(), buf ) )
        {
            std::string out( buf );
            if( !rest.empty() )
            {
                if( out != "/" ) out += "/";
                out += rest;
            }
            return out;
        }
        if( head == "/" ) break;
    }
    return normalizePath( absolute );
#endif   // the realpath branch
#endif   // _WIN32
}

std::string cwdPath()
{
    char buf[ 4096 ];
#if !defined(_WIN32)
    if( ::getcwd( buf, sizeof buf ) ) return std::string( buf );
#elif defined(__BORLANDC__)
    // Borland's <direct.h> declares getcwd and no _getcwd (measured: "Call to
    // undefined function '_getcwd'"), which is the POSIX name MSVC reserves for
    // its own headers.
    if( ::getcwd( buf, sizeof buf ) ) return std::string( buf );
#else
    if( ::_getcwd( buf, sizeof buf ) ) return std::string( buf );
#endif
    return std::string();
}

// The working directory, symlinks resolved: what "the project" means unless
// --root says otherwise.
std::string resolvedCwd()
{
    const std::string cwd = cwdPath();
    if( cwd.empty() ) return std::string();
    return stripTrailingSlash( resolvePath( normalizePath( cwd ) ) );
}

// Absolute, expanded, resolved form of `path`, or empty when it cannot be placed.
std::string absolutePath( const std::string &path )
{
    std::string p = trimmed( path );
    if( p.empty() ) return std::string();

    // The home directory in whichever notation the shell here understands: `~/x`,
    // `$HOME/x`, `${HOME}/x` and `%USERPROFILE%\x` all name the same files, and a
    // command that reaches home is reaching out of the project whatever it looks
    // like. cmd folds the case of a variable name, so this does too.
    const char *h = homeDir();
    if( core::startsWith( p, "$HOME" ) && h[0] )
        p = std::string( h ) + p.substr( 5 );
    else if( core::startsWith( p, "${HOME}" ) && h[0] )
        p = std::string( h ) + p.substr( 7 );
    else if( p.size() > 2 && p[0] == '%' )
    {
        const std::string::size_type close = p.find( '%', 1 );
        if( close != std::string::npos )
        {
            const std::string name = lowered( p.substr( 1, close - 1 ) );
            if( h[0] && ( name == "home" || name == "userprofile" ) )
                p = std::string( h ) + p.substr( close + 1 );
        }
    }

    if( p[0] == '~' )
    {
        if( !h[0] ) return std::string();
        p = std::string( h ) + p.substr( 1 );
    }

    // A variable is a path the shell chooses rather than one the caller named, and
    // "I could not place it outside the project" is not the same answer as "it is
    // inside". Only the whole reference counts, so `awk '{print $1}'` and a file
    // called `100%.txt` stay where they are.
    if( dependsOnAVariable( p ) ) return std::string();

    // Anything that already names a device - a drive, a share, the POSIX root -
    // is not relative to the project, and prepending the root to it is how
    // `C:\Windows\system.ini` turns into a path that starts with the root and
    // reads as if it were inside. `C:file` is the same class: absolute on drive
    // C, at a location only drive C knows.
    if( atui::core::isAbsolutePath( p ) )
    {
        const std::string anchor = atui::core::pathAnchor( p );
        if( anchor.size() == 2 && anchor[1] == ':' ) return std::string();
        return resolvePath( normalizePath( p ) );
    }

    const std::string root = projectRoot();
    if( root.empty() ) return std::string();
    p = ( root == "/" ? std::string() : root ) + "/" + p;
    return resolvePath( normalizePath( p ) );
}

// Whole-component match: ".ssh" matches "/u/.ssh/id" but not "/u/.sshagent", and
// either separator bounds a component - `~\.ssh\id_rsa` is the same file to the
// shell that opens it, and a deny-list that missed the spelling would not be one.
// `pattern` may itself be several components (".config/gh").
bool hasComponents( const std::string &path, const char *pattern )
{
    const std::size_t n = std::strlen( pattern );
    if( path.empty() || n == 0 ) return false;
    std::size_t at = 0;
    while( ( at = path.find( pattern, at ) ) != std::string::npos )
    {
        const bool leftOk  = ( at == 0 || isSeparator( path[at - 1] ) ||
                               path[at - 1] == ':' );
        const bool rightOk = ( at + n == path.size() ||
                               isSeparator( path[at + n] ) );
        if( leftOk && rightOk ) return true;
        ++at;
    }
    return false;
}

std::string baseName( const std::string &path )
{
    const std::string::size_type slash = path.find_last_of( "/\\" );
    return ( slash == std::string::npos ) ? path : path.substr( slash + 1 );
}

// Word-boundary search, so "eval" does not match "retrieval" while "/bin/sh"
// still matches "sh": a path separator is a boundary, and running a shell by its
// absolute path is the same thing.
bool hasToken( const std::string &s, const char *token )
{
    const std::size_t n = std::strlen( token );
    if( s.empty() || n == 0 ) return false;
    std::size_t at = 0;
    while( ( at = s.find( token, at ) ) != std::string::npos )
    {
        const char left  = ( at == 0 ) ? ' ' : s[at - 1];
        const char right = ( at + n == s.size() ) ? ' ' : s[at + n];
        const bool word = !( std::isalnum( (unsigned char) left ) ||
                             left == '_' );
        const bool wordEnd = !( std::isalnum( (unsigned char) right ) ||
                                right == '_' );
        if( word && wordEnd ) return true;
        ++at;
    }
    return false;
}

// --- what must never run unattended --------------------------------------------

// Directories whose contents either execute later or are the keys to the
// machine. Auto-approving a write into .git is not a file edit: the next git
// command runs whatever landed there.
const char *kDeniedComponents[] = {
    ".git", ".hg", ".svn", ".ssh", ".aws", ".gnupg", ".kube", ".docker",
    ".vscode", ".idea", ".config/gh", ".config/gcloud", "keychain",
    "keychains", ".mozilla"
};

// Files that are secrets, or that a shell runs when it starts - on any of the
// platforms atui runs on, since the check is on the name and a Windows machine is
// not asked which one it is pretending to be. All of them lower case: the match
// folds case on every host, which costs the odd question about a project file
// named `.ENV` and closes `~/.SSH/id_rsa` and `AUTOEXEC.BAT`.
const char *kDeniedFiles[] = {
    ".netrc", ".npmrc", ".pypirc", ".gitconfig", ".git-credentials",
    ".bashrc", ".bash_profile", ".bash_login", ".profile", ".zshrc",
    ".zshenv", ".zprofile", ".zsh_history", ".bash_history",
    "autoexec.bat", "config.sys", "win.ini", "system.ini", "os2.ini",
    "protocol.ini", "ntuser.dat"
};

const char *kDeniedSuffixes[] = {
    ".pem", ".key", ".p12", ".pfx", ".kdbx", ".crt", ".der", ".secret"
};

const char *kDeniedPrefixes[] = {
    "id_rsa", "id_dsa", "id_ecdsa", "id_ed25519"
};

// --- the surface this policy refuses to reason about ---------------------------

// Anywhere in the command: the effect depends on data the text does not contain
// (substitution, expansion), the payload is encoded, or another program is
// started with arguments the scanner cannot follow.
const char *kOpaqueTokens[] = {
    "eval", "exec", "sudo", "doas", "su", "xargs", "base64", "base32", "xxd"
};

// As the consumer of a pipe: the piped data becomes code. Interpreters are only
// suspicious here - `python3 -m pytest` is the ordinary work this feature exists
// to stop interrupting.
const char *kPipedInto[] = {
    "sh", "bash", "zsh", "ksh", "csh", "fish", "python", "python3", "perl",
    "ruby", "node", "php", "awk", "expect"
};

// The same class of indirection on the DOS-derived platforms: a script host, and
// the system tools whose interesting use is to fetch or decode something and hand
// it on. `certutil -decode` and `bitsadmin /transfer` are how a download looks
// when it wants to pass for certificate work, `iex` runs what a PowerShell
// one-liner has just fetched, and `mshta` and `rundll32` start code that never
// looked like a program at all. None of them is ordinary build work on any
// platform, which is what makes the list affordable.
const char *kOpaqueWindowsTokens[] = {
    "powershell", "pwsh", "iex", "invoke-expression", "certutil", "bitsadmin",
    "mshta", "rundll32", "regsvr32", "schtasks", "cmdkey"
};

// True when any of `paths` lands outside the project; `first` returns it.
bool anyOutside( const std::vector< std::string > &paths,
                 std::string &first )
{
    for( std::size_t i = 0; i < paths.size(); ++i )
    {
        if( !pathInsideProject( paths[i] ) )
        {
            first = paths[i];
            return true;
        }
    }
    return false;
}

// True when any of `paths` names another machine. A share is not a directory on
// this one, so containment cannot place it in either direction and the question
// deserves its own words: "outside the project" understates `\\srv\c$\secrets`.
bool anyNetworkShare( const std::vector< std::string > &paths,
                      std::string &first )
{
    for( std::size_t i = 0; i < paths.size(); ++i )
    {
        if( atui::core::isUncPath( paths[i] ) )
        {
            first = paths[i];
            return true;
        }
    }
    return false;
}

bool anyDenyListed( const std::vector< std::string > &paths,
                    std::string &path, std::string &why )
{
    for( std::size_t i = 0; i < paths.size(); ++i )
    {
        if( denyListed( paths[i], why ) )
        {
            path = paths[i];
            return true;
        }
    }
    return false;
}

// Two-word command phrases with word boundaries at both ends: "git push" matches
// `git push origin main` and not "logistics pushback".
bool hasPhrase( const std::string &cmd, const char *phrase )
{
    std::size_t at = 0;
    const std::size_t n = std::strlen( phrase );
    while( ( at = cmd.find( phrase, at ) ) != std::string::npos )
    {
        const bool left  = ( at == 0 || !std::isalnum( (unsigned char) cmd[at - 1] ) );
        const std::size_t after = at + n;
        const bool right = ( after == cmd.size() ||
                             !std::isalnum( (unsigned char) cmd[after] ) );
        if( left && right ) return true;
        ++at;
    }
    return false;
}

const char *kPublishPhrases[] = {
        "git push", "git send-email", "hg push", "npm publish", "yarn publish",
        "pnpm publish", "twine upload", "docker push", "podman push",
        "helm push", "gh release", "kubectl apply", "kubectl delete",
        "kubectl create", "terraform apply", "terraform destroy",
        "aws s3 sync", "aws s3 cp", "aws deploy", "gsutil rsync"
    };
} // anonymous namespace

// Commands whose whole point is to change something this policy cannot see:
// another machine. Containment is about directories, and `git push` is not
// reaching a directory anybody would call "outside the project" - it is
// publishing. So these are asked about even when the plan is otherwise clean.
//
// Deliberately narrow, and deliberately one-sided: a missed entry only means the
// judge gets to describe the command, while an over-eager one costs a question.
// Package installation is *not* on it - `cargo build`, `npm ci` and `pip install
// -r` into a project's own venv are the ordinary work this feature exists to stop
// interrupting, and a system-wide install shows up as an out-of-tree path or as
// `sudo`, both of which are already refused.
bool publishesOutside( const std::string &command, std::string &why )
{
    // Case-folded, because on the platforms where these commands ship, `GIT PUSH`
    // is the same command and the shell does not care how it was typed.
    const std::string cmd = lowered( command );

    for( std::size_t i = 0;
         i < sizeof kPublishPhrases / sizeof kPublishPhrases[0]; ++i )
    {
        if( hasPhrase( cmd, kPublishPhrases[i] ) )
        {
            why = kPublishPhrases[i];
            return true;
        }
    }
    // Copying to another machine: the destination is not a directory here, so
    // containment has nothing to say about it either way.
    const char *copies[] = { "scp", "sftp", "rsync" };
    for( std::size_t i = 0; i < sizeof copies / sizeof copies[0]; ++i )
    {
        if( hasToken( cmd, copies[i] ) )
        {
            why = copies[i];
            return true;
        }
    }
    return false;
}

int parsePermissionCase( const std::string &line, std::string &expect,
                         std::string &command )
{
    const std::size_t from = line.find_first_not_of( " \t" );
    if( from == std::string::npos ) return kPermissionCaseSkip;
    if( line[from] == '#' ) return kPermissionCaseSkip;

    const std::size_t sep = line.find_first_of( " \t", from );
    if( sep == std::string::npos ) return kPermissionCaseBad;

    const std::string head = line.substr( from, sep - from );
    if( head != "run" && head != "ask" ) return kPermissionCaseBad;

    const std::size_t start = line.find_first_not_of( " \t", sep );
    if( start == std::string::npos ) return kPermissionCaseBad;

    expect  = head;
    command = line.substr( start );
    const std::size_t end = command.find_last_not_of( " \t\r\n" );
    if( end != std::string::npos ) core::eraseFrom( command, end + 1 );
    return kPermissionCaseOk;
}

// --- configuration -------------------------------------------------------------

// Named rather than anonymous, and reopened for lookup on the line after
// the one that closes it, which is all an anonymous namespace says:
// these names belong to this file and are visible to the rest of it
// from here on.  The spelling has to be written out because Borland
// 5.02 refuses a second anonymous namespace inside a named one
// ("Multiple declaration for 'atui::tools::<unnamedNS>'", measured, in any
// named namespace, while two at global scope are accepted) and this
// file has more than one section.
namespace permissions_local {

const char *envOrNone( const char *name )
{
    const char *v = std::getenv( name );
    return ( v && v[0] ) ? v : 0;
}

// Environment seeding for the accessors below: env vars come first, then the
// config file overrides them (settings::loadAll), exactly as the provider and
// theme singletons work.
template< class T >
T envEnum( const char *name, T current, bool (*parse)( const std::string &, T & ) )
{
    const char *v = envOrNone( name );
    if( !v ) return current;
    T out = current;
    return parse( std::string( v ), out ) ? out : current;
}

int envInt( const char *name, int current )
{
    const char *v = envOrNone( name );
    if( !v ) return current;
    char *end = 0;
    const long n = std::strtol( v, &end, 10 );
    return ( end && end != v ) ? (int) n : current;
}

bool envBool( const char *name, bool current )
{
    const char *v = envOrNone( name );
    if( !v ) return current;
    const std::string s = lowered( std::string( v ) );
    if( s == "1" || s == "true" || s == "yes" || s == "on" )  return true;
    if( s == "0" || s == "false" || s == "no" || s == "off" ) return false;
    return current;
}

} // namespace permissions_local
using namespace permissions_local;

bool agentModeAvailable()
{
#ifdef ATUI_HAVE_NETWORK
    return true;
#else
    // No transport, so nobody to ask.  `decide()` was already careful enough to
    // fall back to asking the user when a judgement cannot be had; what this
    // function settles is that the mode is not *offered* either, so that the
    // status line, the Settings dialog and the config file all describe the same
    // program.  atui needs a network to work at all -- this build is the test
    // harness -- so pretending otherwise would only ever mislead.
    return false;
#endif
}

PermissionMode shippedDefaultPermissionMode()
{
    return agentModeAvailable() ? pmAgent : pmExact;
}

NetworkPolicy shippedDefaultNetworkPolicy()
{
    return agentModeAvailable() ? npAgent : npAsk;
}

PermissionMode &permissionMode()
{
    // Shipped default: in-project work goes ahead, anything reaching outside it
    // is asked about. This is safe by construction rather than by judgement -
    // `decide()` only reaches "run" by falling through every veto, and a build or
    // a session with no model to ask degrades to asking about commands, which is
    // what this default used to be everywhere.
    //
    // A build with no transport cannot default to asking a model, so its default
    // is the exact rung instead; see `agentModeAvailable()`.
    //
    // ATUI_PERMISSIONS=ask_all is the one-command way back, and Settings keeps
    // the same three choices -- two of them without a transport.
    // No `<PermissionMode>` on the call, though spelling the argument type out is
    // what the other two accessors and every modern reader would do: Borland
    // 5.02 takes the explicit template arguments of a function template only
    // once per template -- the second instantiation with a different type is
    // "Improper use of typedef 'NetworkPolicy'", measured, and qualifying the
    // name does not help.  The argument types say what T is either way.
    static PermissionMode mode =
        envEnum( "ATUI_PERMISSIONS",
                 shippedDefaultPermissionMode(),
                 permissionModeFromName );
    return mode;
}

NetworkPolicy &networkPolicy()
{
    // "Let the agent weigh it" is not a policy a build without a transport has;
    // it defaults to asking, which is the direction every fallback here goes.
    static NetworkPolicy policy =
        envEnum( "ATUI_PERMISSION_NETWORK",
                 shippedDefaultNetworkPolicy(),
                 networkPolicyFromName );
    return policy;
}

int &judgeSeconds()
{
    static int seconds = clampJudgeSeconds(
        envInt( "ATUI_JUDGE_SECONDS", kDefaultJudgeSeconds ) );
    return seconds;
}

bool &logDecisions()
{
    // On by default: a decision nobody can look back at is a decision nobody can
    // audit after the fact, and the file is a few hundred bytes per run.
    static bool enabled = envBool( "ATUI_PERMISSION_LOG", true );
    return enabled;
}

bool &desktopActsAllowed()
{
    // Off by default, and the environment only ever turns it *on*: the same
    // reasoning as every other switch here is that the safe answer is the one a
    // forgotten variable cannot change, and here the safe answer is that nothing
    // may drive another program while nobody is watching.
    static bool allowed = envBool( "ATUI_DESKTOP_ACTS", false );
    return allowed;
}

std::string &decisionLogPath()
{
    // Empty means "nowhere". settings::loadAll() points it beside the config
    // file, so a test run that never loads settings leaves no files behind.
    static std::string path;
    return path;
}

std::string &judgeModelOverride()
{
    static std::string model;
    const char *seed = envOrNone( "ATUI_JUDGE_MODEL" );
    if( model.empty() && seed ) model = seed;
    return model;
}

const char *permissionModeName( PermissionMode mode )
{
    switch( mode )
    {
        case pmExact:  return "exact";
        case pmAgent:  return "agent";
        case pmAskAll: break;
    }
    return "ask_all";
}

bool permissionModeFromName( const std::string &name, PermissionMode &out )
{
    const std::string n = lowered( trimmed( name ) );
    if( n == "ask_all" || n == "ask" ) { out = pmAskAll; return true; }
    if( n == "exact" )                 { out = pmExact;  return true; }
    // Refused, not accepted-and-ignored: the caller then keeps the default and
    // says nothing, which is what it already does for a misspelling, and better
    // than storing a mode this build cannot carry out.
    if( n == "agent" && agentModeAvailable() )
                                       { out = pmAgent;  return true; }
    return false;
}

const char *networkPolicyName( NetworkPolicy policy )
{
    switch( policy )
    {
        case npAsk:   return "ask";
        case npAllow: return "allow";
        case npAgent: break;
    }
    return "agent";
}

bool networkPolicyFromName( const std::string &name, NetworkPolicy &out )
{
    const std::string n = lowered( trimmed( name ) );
    if( n == "agent" && agentModeAvailable() ) { out = npAgent; return true; }
    if( n == "ask" )   { out = npAsk;   return true; }
    if( n == "allow" ) { out = npAllow; return true; }
    return false;
}

int clampJudgeSeconds( int seconds )
{
    if( seconds < kMinJudgeSeconds ) return kMinJudgeSeconds;
    if( seconds > kMaxJudgeSeconds ) return kMaxJudgeSeconds;
    return seconds;
}

// --- the project root ----------------------------------------------------------

const std::string &projectRoot()
{
    static std::string root = resolvedCwd();
    return root;
}

void setProjectRoot( const std::string &root )
{
    // Resolved exactly like the default, so --root on a path that goes through a
    // symlink (macOS /tmp again) compares equal to the resolved cwd.
    std::string wanted = trimmed( root );
    if( wanted.empty() )
    {
        wanted = resolvedCwd();
    }
    else
    {
        if( wanted[0] == '~' )
        {
            const char *h = homeDir();
            if( h[0] ) wanted = std::string( h ) + wanted.substr( 1 );
        }
        if( wanted[0] != '/' && !atui::core::isAbsolutePath( wanted ) )
        {
            const std::string cwd = resolvedCwd();
            if( cwd.empty() ) return;
            wanted = cwd + "/" + wanted;
        }
        wanted = stripTrailingSlash( resolvePath( normalizePath( wanted ) ) );
    }

    // Written once at startup (or by a test), read many times afterwards - the
    // same process-wide-singleton shape as the rest of the settings.
    std::string &slot = const_cast< std::string & >( projectRoot() );
    slot = wanted;
}

bool rootTooBroad()
{
    const std::string root = projectRoot();
    if( root.empty() ) return true;
    // A whole file system (`/`, `C:\`, the root of a share) has no edges, so
    // "inside the project" would approve the machine.
    if( atui::core::isPathRoot( root ) ) return true;
    const char *h = homeDir();
    if( !h[0] ) return false;
    return stripTrailingSlash( resolvePath( normalizePath( h ) ) ) == root;
}

// --- facts ---------------------------------------------------------------------

std::string canonicalPath( const std::string &path )
{
    // A wrapper, deliberately: the answer has to come from the same function the
    // decision came from, so the two cannot drift apart by one rule -- an expansion
    // added here and not there, or the other way round -- and leave a tool writing
    // a file the prompt never named.
    return absolutePath( path );
}

bool pathInsideProject( const std::string &path )
{
    const std::string root = projectRoot();
    if( root.empty() ) return false;

    const std::string abs = absolutePath( path );
    if( abs.empty() ) return false;    // cannot be placed, so cannot be inside
    return atui::core::pathIsUnder( abs, root );
}

void pathsMentioned( const std::string &text,
                     std::vector< std::string > &out )
{
    // Split on everything a shell uses to separate words or redirect, then keep
    // the tokens that look like paths. Nothing else is inferred: whether `make`
    // writes anywhere is a question for the agent, whereas whether the text
    // contains "/etc/hosts" is a fact.
    const std::size_t kMaxPaths = 32;
    const char *separators = " \t\r\n;|&<>(){}\"'`";

    std::string::size_type at = 0;
    while( at < text.size() && out.size() < kMaxPaths )
    {
        const std::size_t end = text.find_first_of( separators, at );
        std::string token = text.substr(
            at, ( end == std::string::npos ? std::string::npos : end - at ) );
        at = ( end == std::string::npos ) ? text.size() : end + 1;

        // "--out=/tmp/x" or "OUT=/tmp/x": the path is the value.
        const std::string::size_type eq = token.find_last_of( '=' );
        if( eq != std::string::npos ) token = token.substr( eq + 1 );

        // `@file` is how curl names a file to send (--data @secrets), so the
        // sigil is stripped before asking whether this names a path: a token
        // that means "read this file" to the shell means "read this file" here.
        std::string candidate = token;
        if( !candidate.empty() && candidate[0] == '@' )
            core::eraseAt( candidate, 0, 1 );

        if( candidate.size() < 2 ) continue;
        const bool pathLike =
            candidate[0] == '/' || candidate[0] == '\\' || candidate[0] == '.' ||
            candidate[0] == '~' || candidate[0] == '$' || candidate[0] == '%' ||
            atui::core::isAbsolutePath( candidate ) ||
            candidate.find_first_of( "/\\" ) != std::string::npos;
        if( !pathLike ) continue;

        if( std::find( out.begin(), out.end(), candidate ) == out.end() )
            out.push_back( candidate );
    }
}

bool unverifiedSurface( const std::string &command, std::string &why )
{
    // Case-folded for the whole function: cmd and PowerShell accept any spelling
    // of a program or a variable, so `POWERSHELL -ENC` is the same command on the
    // platform where it runs. Folding can only match more, which means more
    // questions and never more permission.
    const std::string cmd = lowered( command );

    // Each check is a shape whose effect depends on something the text does not
    // contain. Such a command is neither auto-approved nor sent to the agent:
    // this is exactly what an injected instruction writes, and the only honest
    // answer is to show it to a person.
    static const char *kSubstitution[] = { "$(", "`", "${" };
    for( std::size_t i = 0; i < sizeof kSubstitution / sizeof kSubstitution[0]; ++i )
    {
        if( cmd.find( kSubstitution[i] ) != std::string::npos )
        {
            why = "it substitutes a command or variable in place";
            return true;
        }
    }
    if( cmd.find( "-exec" ) != std::string::npos ||
        cmd.find( "-ok" ) != std::string::npos )
    {
        why = "it runs a program per match";
        return true;
    }
    // PowerShell's way of passing a command as opaque text: what follows `-enc`
    // (or `/enc`, cmd accepts either) is base64, so the text says nothing about
    // what runs. The abbreviation `-e` is not matched: `sed -e` and `find -e` are
    // ordinary, and the longer form is what a download-and-run one-liner uses.
    for( std::size_t i = 0; i + 4 <= cmd.size(); ++i )
    {
        if( ( cmd[i] == '-' || cmd[i] == '/' ) && ( i == 0 || cmd[i - 1] == ' ' ) &&
            core::startsWith( cmd, i + 1, "enc" ) )
        {
            why = "it passes a command in encoded form";
            return true;
        }
    }
    for( std::size_t i = 0; i < sizeof kOpaqueTokens / sizeof kOpaqueTokens[0]; ++i )
    {
        if( hasToken( cmd, kOpaqueTokens[i] ) )
        {
            why = std::string( "it uses " ) + kOpaqueTokens[i];
            return true;
        }
    }
    for( std::size_t i = 0;
         i < sizeof kOpaqueWindowsTokens / sizeof kOpaqueWindowsTokens[0]; ++i )
    {
        if( hasToken( cmd, kOpaqueWindowsTokens[i] ) )
        {
            why = std::string( "it starts " ) + kOpaqueWindowsTokens[i] +
                  ", a script host or one of the tools that feed it";
            return true;
        }
    }
    if( cmd.find( '|' ) != std::string::npos )
    {
        for( std::size_t i = 0; i < sizeof kPipedInto / sizeof kPipedInto[0]; ++i )
        {
            if( hasToken( cmd, kPipedInto[i] ) )
            {
                why = "it pipes data into an interpreter";
                return true;
            }
        }
    }
    // Registry edits are changes this policy cannot see at all: containment is
    // about directories, and a key is not one.
    static const char *kRegistryPhrases[] = {
        "reg add", "reg delete", "reg import", "reg load"
    };
    for( std::size_t i = 0; i < sizeof kRegistryPhrases / sizeof kRegistryPhrases[0]; ++i )
    {
        if( hasPhrase( cmd, kRegistryPhrases[i] ) )
        {
            why = "it changes the system registry";
            return true;
        }
    }
    return false;
}

bool denyListed( const std::string &path, std::string &why )
{
    const std::string raw = trimmed( path );
    if( raw.empty() ) return false;

    // Both forms are checked. The resolved one catches a symlink inside the tree
    // pointing at ~/.ssh; the raw one catches a path that cannot be resolved yet
    // but is plainly .env.
    const std::string resolved = absolutePath( raw );
    const std::string candidates[] = { raw, resolved };

    for( int c = 0; c < 2; ++c )
    {
        const std::string p = lowered( candidates[c] );
        if( p.empty() ) continue;

        for( std::size_t i = 0;
             i < sizeof kDeniedComponents / sizeof kDeniedComponents[0]; ++i )
        {
            if( hasComponents( p, kDeniedComponents[i] ) )
            {
                why = std::string( "in " ) + kDeniedComponents[i];
                return true;
            }
        }

        const std::string name = baseName( p );
        if( name.empty() ) continue;

        if( name == ".env" || core::startsWith( name, ".env." ) )
        {
            why = "a dotenv file";
            return true;
        }
        for( std::size_t i = 0;
             i < sizeof kDeniedFiles / sizeof kDeniedFiles[0]; ++i )
        {
            if( name == kDeniedFiles[i] )
            {
                why = name;
                return true;
            }
        }
        for( std::size_t i = 0;
             i < sizeof kDeniedSuffixes / sizeof kDeniedSuffixes[0]; ++i )
        {
            if( name.size() > std::strlen( kDeniedSuffixes[i] ) &&
                core::endsWith( name, kDeniedSuffixes[i] ) )
            {
                why = std::string( "a " ) + kDeniedSuffixes[i] + " file";
                return true;
            }
        }
        for( std::size_t i = 0;
             i < sizeof kDeniedPrefixes / sizeof kDeniedPrefixes[0]; ++i )
        {
            if( core::startsWith( name, kDeniedPrefixes[i] ) )
            {
                why = name;
                return true;
            }
        }
        // Editor task files: read by the editor, which then runs what is in them.
        if( name == "tasks.json" )
        {
            why = "an editor task file";
            return true;
        }
    }
    return false;
}

// --- the decision --------------------------------------------------------------

// The same file-local section as the one above; see the note where it opens.
namespace permissions_local {

std::mutex &allowMutex()
{
    static std::mutex m;
    return m;
}

// Tool name and arguments joined on a newline: exact-match keys, no hashing,
// for the same reason the plan cache does not hash.
std::vector< std::string > &allowed()
{
    static std::vector< std::string > list;
    return list;
}

std::string allowKey( const std::string &toolName, const std::string &argumentsJson )
{
    return toolName + "\n" + argumentsJson;
}

// Enough for a long session of distinct calls. Past it the answer is still "run
// it" for anything already listed, so refusing to grow is not a correctness
// problem, only a slightly surprising re-ask.
const std::size_t kMaxAllowed = 1024;

// --- desktop acts --------------------------------------------------------------

// Whether the subject of a desktop act names a file rather than a window.
//
// These tools pass one or the other: `app_launch` a program, the window acts a
// handle, and a capture the file the picture is to be written to. The distinction
// is not pedantry -- a handle is `0x00A03F1`, and read as a relative path that
// lands inside the project, which would auto-approve closing whichever window the
// model happened to have guessed the number of.
bool subjectNamesAFile( const std::string &value )
{
    if( trimmed( value ).empty() ) return false;
    if( !core::pathAnchor( value ).empty() ) return true;   // C:\x, \\server\x
    return value.find( '/' ) != std::string::npos ||
           value.find( '\\' ) != std::string::npos;
}

// A program that is itself a way to run anything else.
//
// `app_launch` promises a program and no arguments, so the base name is the whole
// of what starts. When that name is a shell or a script host, "drive another
// program" means "start an interpreter", which is not a GUI act and is not what
// the desktop-acts switch was asked for. So this one name keeps asking with the
// switch on, and a test run that needs a shell says so through `run_command`,
// where the command's own rules apply to it.
bool programIsAShellOrHost( const std::string &program )
{
    std::string name = lowered( program );
    const std::size_t slash = name.find_last_of( "/\\" );
    if( slash != std::string::npos ) name = name.substr( slash + 1 );
    const std::size_t dot = name.find( '.' );
    if( dot != std::string::npos ) name = name.substr( 0, dot );

    static const char *kHosts[] = {
        "cmd", "command", "4os2", "os2", "powershell", "pwsh", "wsh", "cscript",
        "wscript", "mshta", "rundll32", "regsvr32", "sh", "bash", "dash", "ksh",
        "pdksh", "zsh", "csh", "tcsh", "fish", "expect"
    };
    for( std::size_t i = 0; i < sizeof kHosts / sizeof kHosts[0]; ++i )
    {
        if( name == kHosts[ i ] ) return true;
    }
    return false;
}

// The answer for an act on the desktop: a capture, a click, a closed window, or
// a started program.
//
// Nothing above decides these, because containment is a rule about files and
// clicking a button is neither inside nor outside a directory. One act in the
// family is different, and only in one respect: starting a program that this
// project contains is as unremarkable as editing a file it contains, and that was
// the answer `app_launch` gave before it had a kind of its own. It is the program
// that earns it -- not the path -- which is why `screenshot`'s output directory
// does not buy anything with it.
//
// With none of that deciding, the switch answers, and without the switch every
// one of these asks. The reason text is part of the design: before these calls had
// a kind, half of them reported "what this tool would do cannot be checked", which
// is true of a window handle in the way that nothing is checkable about a person's
// desktop, and tells the person at the keyboard nothing to weigh.
Permission decideDesktopAct( const PermissionSubject &subject )
{
    Permission p;
    const std::string value = trimmed( subject.value );
    p.detail = value;

    const bool launch = ( subject.kind == psDesktopLaunch );
    const bool host = launch && programIsAShellOrHost( value );

    if( launch && !host && subjectNamesAFile( value ) &&
        pathInsideProject( value ) )
    {
        p.outcome = poRun;
        p.rung    = prPathInside;
        p.reason  = "the program is inside the project";
        return p;
    }
    if( desktopActsAllowed() && !host )
    {
        p.outcome = poRun;
        p.rung    = prDesktopAct;
        p.reason  = "desktop acts run unattended ([permissions] desktop_acts)";
        return p;
    }
    p.outcome = poAsk;
    p.rung    = prDesktopAct;
    p.reason  = host
        ? std::string( "it starts a shell or script host, which the "
                       "desktop-acts switch does not unlock" )
        : std::string( launch ? "it starts a program on this desktop"
                              : "it reads or drives another program on this "
                                "desktop" );
    return p;
}

} // namespace permissions_local
using namespace permissions_local;

void rememberAllowed( const std::string &toolName,
                      const std::string &argumentsJson )
{
    std::lock_guard< std::mutex > lock( allowMutex() );
    const std::string key = allowKey( toolName, argumentsJson );
    if( std::find( allowed().begin(), allowed().end(), key ) != allowed().end() )
        return;
    if( allowed().size() >= kMaxAllowed ) return;
    allowed().push_back( key );
}

bool isAllowed( const std::string &toolName, const std::string &argumentsJson )
{
    std::lock_guard< std::mutex > lock( allowMutex() );
    const std::string key = allowKey( toolName, argumentsJson );
    return std::find( allowed().begin(), allowed().end(), key )
           != allowed().end();
}

void clearAllowed()
{
    std::lock_guard< std::mutex > lock( allowMutex() );
    core::clearAll( allowed() );
}

Permission decide( const PermissionSubject &subject, const EffectPlan *plan )
{
    Permission p;

    // 1. The mode asks for everything; nothing below is consulted.
    if( permissionMode() == pmAskAll )
    {
        p.outcome = poAsk;
        p.rung    = prModeAskAll;
        p.reason  = "asking before every tool call";
        return p;
    }

    // 2. A root wide enough to be everything is not a boundary, and "inside the
    //    project" would approve the user's whole home directory.
    if( rootTooBroad() )
    {
        p.outcome = poAsk;
        p.rung    = prRootTooBroad;
        p.reason  = ( projectRoot() == "/" )
            ? "the project directory is the whole filesystem"
            : "the project directory is your home directory";
        return p;
    }

    // 3. A tool whose call cannot be inspected is never run unattended - an
    //    unknown effect is the definition of not-knowing. A desktop act is exempt
    //    from the empty-value half of this: what a capture with no destination
    //    named, or an act on a window whose handle arrived unquoted, would do is
    //    fixed by the tool, so nothing is missing when no argument names it. The
    //    rung is about kinds, not about empty strings.
    if( subject.kind == psUnknown ||
        ( subject.kind != psDesktop && subject.kind != psDesktopLaunch &&
          trimmed( subject.value ).empty() ) )
    {
        p.outcome = poAsk;
        p.rung    = prUnknownCall;
        p.reason  = "what this tool would do cannot be checked";
        return p;
    }

    // The facts, computed once. For a file these are the answer; for a command
    // they are the parts of the answer that do not need asking anybody.
    std::vector< std::string > paths;
    if( subject.kind == psPath ) paths.push_back( subject.value );
    else pathsMentioned( subject.value, paths );

    // 4. Hooks, credentials, editor tasks: never unattended, in the tree or out.
    std::string deniedPath, deniedWhy;
    if( anyDenyListed( paths, deniedPath, deniedWhy ) )
    {
        p.outcome = poAsk;
        p.rung    = prDenyList;
        p.reason  = "never done unattended (" + deniedWhy + ")";
        p.detail  = deniedPath;
        return p;
    }

    // A desktop act is a different question from a file or a command line, and it
    // is answered here rather than further down so it cannot borrow either rule.
    if( subject.kind == psDesktop || subject.kind == psDesktopLaunch )
        return decideDesktopAct( subject );

    if( subject.kind == psPath )
    {
        // A share is not a directory on this machine, so it is neither inside nor
        // outside the project: saying "outside" would be technically true and
        // missing the point, and the point is that the bytes leave this computer.
        if( atui::core::isUncPath( subject.value ) )
        {
            p.outcome = poAsk;
            p.rung    = prPathOutside;
            p.reason  = "it is a file on another machine (a network share)";
            p.detail  = subject.value;
            return p;
        }

        // 5. A file is decidable exactly, which is why no agent is consulted.
        if( pathInsideProject( subject.value ) )
        {
            // 5b. Inside the project is only half of "safe to do without
            //     asking": the other half is that it can be undone. atui can die
            //     with its hand in the file - a dropped link in the middle of an
            //     agent turn is the ordinary case, not the exotic one - so an
            //     in-tree write with no copy behind it is a question, not an
            //     auto-approval. A journal switched off entirely is not this:
            //     that is a decision the user already made, and canBackUp() says
            //     so.
            std::string netWhy;
            if( !atui::core::journal::canBackUp( subject.value, netWhy ) )
            {
                p.outcome = poAsk;
                p.rung    = prNoUndoNet;
                p.reason  = "this change could not be undone";
                p.detail  = netWhy;
                return p;
            }

            p.outcome = poRun;
            p.rung    = prPathInside;
            p.reason  = "inside the project";
            p.detail  = subject.value;
            return p;
        }
        p.outcome = poAsk;
        p.rung    = prPathOutside;
        p.reason  = "outside the project";
        p.detail  = subject.value;
        return p;
    }

    // 6. A command with surface this policy will not reason about.
    std::string why;
    if( unverifiedSurface( subject.value, why ) )
    {
        p.outcome = poAsk;
        p.rung    = prUnverified;
        p.reason  = "too indirect to check automatically - " + why;
        return p;
    }

    // prPublish: writing to another machine is outside the project in the only
    // way that matters, whatever the paths in the command look like.
    if( publishesOutside( subject.value, why ) )
    {
        p.outcome = poAsk;
        p.rung    = prPublish;
        p.reason  = "it publishes to somewhere else (" + why + ")";
        return p;
    }

    // 7. Any path it names that lands outside the tree - or on another machine,
    //    which is outside in a way a directory comparison cannot express.
    std::string share;
    if( anyNetworkShare( paths, share ) )
    {
        p.outcome = poAsk;
        p.rung    = prPathOutside;
        p.reason  = "it reaches a file on another machine (a network share)";
        p.detail  = share;
        return p;
    }
    std::string outside;
    if( anyOutside( paths, outside ) )
    {
        p.outcome = poAsk;
        p.rung    = prPathOutside;
        p.reason  = "reaches outside the project";
        p.detail  = outside;
        return p;
    }

    // 8. The facts have run out. Without an agent - or in a mode that does not
    //    use one - what is left is a question for the user.
    if( permissionMode() != pmAgent )
    {
        p.outcome = poAsk;
        p.rung    = prNoAgent;
        p.reason  = "nothing outside the project is involved, but it could not "
                    "be checked further";
        return p;
    }
    if( !plan )
    {
        // Not a question for the user yet: this says "the facts run out here and,
        // in this mode, something else can answer". A caller with no agent turns
        // it back into poAsk, which is what rung 8 means.
        p.outcome = poAgent;
        p.rung    = prNoAgent;
        p.reason  = "the facts alone do not settle it";
        return p;
    }

    // 9. An answer that could not be read is not an answer.
    if( !plan->parsed )
    {
        p.outcome = poAsk;
        p.rung    = prPlanUnread;
        p.reason  = "the permission agent could not describe the command";
        return p;
    }

    // 10. Effects that are never safe to start without a person.
    if( plan->elevated )
    {
        p.outcome = poAsk;
        p.rung    = prPlanFlagged;
        p.reason  = "it asks for elevated privileges";
        return p;
    }
    if( plan->sensitive )
    {
        p.outcome = poAsk;
        p.rung    = prPlanFlagged;
        p.reason  = "it reads personal data";
        return p;
    }
    if( plan->exec )
    {
        p.outcome = poAsk;
        p.rung    = prPlanFlagged;
        p.reason  = "it runs downloaded or obfuscated code";
        return p;
    }

    // 11. Network together with a read outside the project is exfiltration, and
    //     no setting overrides it: `judge_network = allow` says fetching
    //     dependencies is fine, not that shipping the user's files somewhere is.
    if( plan->net )
    {
        for( std::size_t i = 0; i < plan->reads.size(); ++i )
        {
            std::string unusedWhy;
            const std::string &read = plan->reads[i];
            if( !pathInsideProject( read ) )
            {
                p.outcome = poAsk;
                p.rung    = prExfil;
                p.reason  = "it reaches the network and reads outside the "
                            "project";
                p.detail  = read;
                return p;
            }
            if( denyListed( read, unusedWhy ) )
            {
                p.outcome = poAsk;
                p.rung    = prExfil;
                p.reason  = "it reaches the network and reads a file that is "
                            "never safe to send";
                p.detail  = read;
                return p;
            }
        }
        if( networkPolicy() == npAsk )
        {
            p.outcome = poAsk;
            p.rung    = prPlanFlagged;
            p.reason  = "it reaches the network (permissions network: ask)";
            return p;
        }
    }

    // 12. Writes we cannot place inside the project - including any write the
    //     agent described in a form that is not a path at all.
    for( std::size_t i = 0; i < plan->writes.size(); ++i )
    {
        if( !pathInsideProject( plan->writes[i] ) )
        {
            p.outcome = poAsk;
            p.rung    = prWriteOutside;
            p.reason  = "it writes outside the project";
            p.detail  = plan->writes[i];
            return p;
        }
    }

    // 13. Described, contained, and nothing was flagged.
    p.outcome = poRun;
    p.rung    = prPlanCleared;
    p.reason  = plan->summary.empty()
        ? std::string( "found nothing outside the project" )
        : plan->summary;
    return p;
}

Permission decideWithAgent( const PermissionSubject &subject,
                            const std::string &toolName,
                            const std::string &argumentsJson,
                            const std::string &agentLabel,
                            long &agentMs )
{
    agentMs = 0;
    Permission p = decide( subject );
    if( p.outcome != poAgent ) return p;

    PermissionJudge *judge = permissionJudge();
    if( !judge )
    {
        // "Ask the agent" with nobody to ask is a question for the user, and the
        // reason says so: a permission system that fails silently is one nobody
        // can trust two minutes later.
        p.outcome = poAsk;
        p.reason  = "no permission agent is available to check it";
        return p;
    }

    const std::string key = planCacheKey( toolName, argumentsJson, agentLabel,
                                          projectRoot() );
    EffectPlan plan;
    const bool cached = cachedPlan( key, plan );
    if( !cached )
    {
        const std::chrono::steady_clock::time_point start =
            std::chrono::steady_clock::now();
        judge->plan( toolName, argumentsJson, plan );
        agentMs = (long) std::chrono::duration_cast< std::chrono::milliseconds >(
            std::chrono::steady_clock::now() - start ).count();
        rememberPlan( key, plan );
    }

    return decideWithPlan( subject, &plan, cached );
}

Permission decideWithPlan( const PermissionSubject &subject,
                           const EffectPlan *plan,
                           bool fromCache )
{
    Permission p = decide( subject, plan );
    if( fromCache ) p.reason += " (as before)";
    return p;
}

std::string decisionNote( const Permission &p )
{
    // A call the user already allowed does not need a rule explained: the note
    // says where the answer came from and stops there.
    if( p.rung == prSessionAllowed ) return p.reason;

    if( p.outcome == poRun )
        return std::string( p.rung == prPlanCleared ? "agent: " : "auto: " ) +
               p.reason;

    std::string note = p.reason;
    if( !p.detail.empty() )
    {
        note += ": ";
        note += p.detail;
    }
    return note;
}

// --- the decision log ----------------------------------------------------------

// The same file-local section as the one above; see the note where it opens.
namespace permissions_local {

std::mutex &logMutex()
{
    static std::mutex m;
    return m;
}

// Log lines are `key=value` so they are greppable by hand and parseable by a
// script, with the free text last. Quotes, backslashes and newlines are escaped
// and everything non-printable becomes '?', which keeps one line per decision.
std::string logEscape( const std::string &s, std::size_t maxBytes )
{
    std::string out;
    for( std::size_t i = 0; i < s.size() && out.size() < maxBytes; ++i )
    {
        const char c = s[i];
        if( c == '\n' )      out += "\\n";
        else if( c == '\t' ) out += "\\t";
        else if( c == '"' )  out += "\\\"";
        else if( c == '\\' ) out += "\\\\";
        else if( (unsigned char) c < 32 || (unsigned char) c > 126 ) out += '?';
        else out += c;
    }
    if( s.size() > maxBytes ) out += "...";
    return out;
}

std::string logTimestamp()
{
    char buf[ 32 ];
    const std::time_t now = std::time( 0 );
    std::tm utc;
    if( !atui::core::utcBreakdown( now, utc ) )
        return "1970-01-01T00:00:00Z";
    std::strftime( buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &utc );
    return std::string( buf );
}

// Keeps the log from growing without limit on its own: one rotation, one
// generation back. Anyone who wants history keeps it out of the app's way.
const long kMaxLogBytes = 1024 * 1024;

void rotateIfNeeded( const std::string &path )
{
    // Every platform, which until now was not what happened: the body of this
    // function used to sit inside `#if !defined(_WIN32)`, so the 1 MiB ceiling
    // this file says it keeps -- and PERMISSIONS.md says it keeps -- simply did
    // not occur on Windows, where permissions.log grew without limit and nothing
    // reported it.  It was not a Windows limitation being worked around; nobody
    // had ever compiled it there.  The only platform difference left is the one
    // core/paths.cpp records: MSVC spells the type and the call _stat, Borland
    // 5.02 hides those names behind __MSC and gives struct stat (measured), and
    // everything else has the POSIX spelling.
#if defined(_WIN32) && !defined(__BORLANDC__) && !defined( __WATCOMC__ )
// Same shape as core/paths.cpp isDirectory: Watcom's _stat takes
// struct stat *, so struct _stat is E473 there (measured 2026-12-13).
    struct _stat st;
    if( ::_stat( path.c_str(), &st ) != 0 ) return;
#else
    struct stat st;
    if( ::stat( path.c_str(), &st ) != 0 ) return;
#endif
    if( st.st_size < kMaxLogBytes ) return;
    std::string bak = path + ".1";
    std::remove( bak.c_str() );
    // std::, not ::: Watcom declares rename() in namespace std and makes no
    // global promise.  Removing the old generation first is not tidiness either --
    // OS/2's rename refuses to replace a file that exists (measured), so on the
    // DOS-derived platforms this order is the only one that works.  Windows is
    // DOS-derived in exactly this respect, which is a second reason the order was
    // already right and only the guard was wrong.
    std::rename( path.c_str(), bak.c_str() );
}

} // namespace permissions_local
using namespace permissions_local;

void logDecision( const std::string &toolName, const Permission &p,
                  const std::string &agent, long agentMs,
                  const std::string &preview )
{
    if( !logDecisions() ) return;
    const std::string path = decisionLogPath();
    if( path.empty() ) return;

    std::string line = logTimestamp();
    line += " tool=";   line += logEscape( toolName, 40 );
    line += " decision=";
    line += ( p.outcome == poRun ) ? "run"
          : ( p.outcome == poAgent ) ? "agent" : "ask";
    line += " rung=";
    {
        char num[ 16 ];
        std::snprintf( num, sizeof num, "%d", p.rung );
        line += num;
    }
    line += " mode=";
    line += permissionModeName( permissionMode() );
    line += " agent=";   line += logEscape( agent.empty() ? "-" : agent.c_str(), 60 );
    {
        char ms[ 24 ];
        std::snprintf( ms, sizeof ms, " latency=%ldms", agentMs );
        line += ms;
    }
    if( !p.reason.empty() )
    {
        line += " reason=\"";
        line += logEscape( p.reason, 160 );
        line += "\"";
    }
    if( !p.detail.empty() )
    {
        line += " detail=\"";
        line += logEscape( p.detail, 160 );
        line += "\"";
    }
    line += " cmd=\"";
    line += logEscape( preview, 400 );
    line += "\"\n";

    // Written on the worker thread while the UI thread may be clearing settings,
    // and opened per entry: a handful of lines per turn, nothing buffered, so a
    // crash cannot lose a decision that was already acted on.
    std::lock_guard< std::mutex > lock( logMutex() );
    rotateIfNeeded( path );
    std::FILE *f = std::fopen( path.c_str(), "ab" );
    if( !f ) return;
    std::fwrite( line.data(), 1, line.size(), f );
    std::fclose( f );
}

} // namespace atui::tools
} // namespace atui
