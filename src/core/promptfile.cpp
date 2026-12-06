// Implementation of the prompt file and its editor. See core/promptfile.h.
#include "core/promptfile.h"

#include "core/hostenv.h"
#include "core/strutil.h"      // clearAll, eraseFrom, eraseAt: Borland has no clear()

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace atui {
namespace core {

std::string &promptsEditorOverride()
{
    static std::string editor;
    return editor;
}

std::string promptsEditor()
{
    if( !promptsEditorOverride().empty() )
        return promptsEditorOverride();
    const char *env = std::getenv( "EDITOR" );
    if( env != 0 && env[ 0 ] != '\0' )
        return env;
#if defined( __OS2__ )
    return "e.exe";
#elif defined( _WIN32 )
    return "notepad.exe";
#else
    return "vi";
#endif
}

bool ensurePromptsFile( const std::string &path, std::string &error )
{
    std::FILE *f = std::fopen( path.c_str(), "rb" );
    if( f != 0 )
    {
        std::fclose( f );
        return true;
    }
    f = std::fopen( path.c_str(), "wb" );
    if( f == 0 )
    {
        error = "cannot create \"" + path + "\"";
        return false;
    }
    std::fclose( f );
    return true;
}

bool loadPromptsFile( const std::string &path, std::string &error )
{
    std::FILE *f = std::fopen( path.c_str(), "rb" );
    if( f == 0 )
    {
        error = "cannot read \"" + path + "\"";
        return false;
    }

    AgentPrompts &p = agentPrompts();
    clearAll( p.extra );

    std::string line;
    std::size_t count = 0;
    for ( ; ; )
    {
        clearAll( line );
        int c;
        for ( ; ; )
        {
            c = std::fgetc( f );
            if( c == EOF )
                break;
            if( c == '\n' )
                break;
            line += (char)c;
        }
        const bool eof = ( c == EOF );
        // CRLF files from Windows-side editors carry the CR; the line
        // is kept even when empty, so the file's own paragraphing
        // shows in the preview. buildSystemMessage drops blanks from
        // what the model reads.
        if( !line.empty() && line[ line.size() - 1 ] == '\r' )
            eraseFrom( line, line.size() - 1 );
        if( eof && line.empty() )
            break;                        // no phantom last line
        p.extra.push_back( line );
        ++count;
        if( count == 500 )
        {
            // A file this long stopped being instructions; reading
            // any more of it into every request is the user's
            // mistake, not the parser's.
            break;
        }
        if( eof )
            break;
    }
    std::fclose( f );
    return true;
}

bool openPromptsEditor( const std::string &path, std::string &error )
{
    if( !ensurePromptsFile( path, error ) )
        return false;

    std::string cmd = promptsEditor() + " ";
#if defined( __unix__ ) || defined( __APPLE__ )
    cmd += quotePosixArg( path );
#else
    cmd += quoteCmdArg( path );
#endif

    // system() through the platform's shell -- and it waits, which is
    // worth stating because this comment used to claim the opposite for
    // two of these platforms.  Measured: OS/2 returned after 26 seconds
    // for a child that lived 25 (tools/os2/probe_spawn.cpp), and the
    // Windows 10 target returned only once notepad was closed.  Unix
    // waits too, and the reload below depends on it.
    //
    // So the application is inside this call for the editor's lifetime,
    // and on a windowed front that means the dialog that made the call is
    // frozen while the person edits.  Where the editor shares the app's
    // own screen that is simply correct -- a text front has nowhere else
    // to put it -- and this function stays as it is.
    //
    // `start <editor>` is the asynchronous form on OS/2 and on Windows,
    // measured as returning at once with the editor still running, so a
    // windowed front that wants its window back has a way to ask for one.
    // It is deliberately not taken here: this function is called by fronts
    // that want the wait and at least one that would rather not, and it has
    // no way to tell them apart.  Wherever that distinction is made, it is
    // not made in this line.
    //
    // The reload below is the Unix half of the promise and it holds: the
    // call waited, so the bytes on disk are the ones the editor left.  The
    // dialog's Reload button serves the other case -- an editor that kept
    // running after the spawn -- and neither platform's default editor,
    // e.exe or notepad.exe, is one.
    if( std::system( cmd.c_str() ) == -1 )
    {
        error = "could not start the editor (" + promptsEditor() + ")";
        return false;
    }
#if defined( __unix__ ) || defined( __APPLE__ )
    std::string ignored;
    loadPromptsFile( path, ignored );
#endif
    return true;
}

std::string quotePosixArg( const std::string &arg )
{
    // The single-quote sandwich: close, escaped quote, reopen. It is
    // the only shell-quoting idiom that needs no second level of
    // escaping -- backticks, dollar signs and exclamation points all
    // ride through untouched.
    std::string out = "'";
    for( std::string::size_type i = 0; i != arg.size(); ++i )
    {
        if( arg[ i ] == '\'' )
            out += "'\\''";
        else
            out += arg[ i ];
    }
    out += "'";
    return out;
}

std::string quoteCmdArg( const std::string &arg )
{
    if( arg.empty() )
        return "\"\"";
    if( arg[ 0 ] == '"' )
        return arg;                       // already wrapped, trust it
    if( arg.find( ' ' ) == std::string::npos
        && arg.find( '\t' ) == std::string::npos )
        return arg;                       // no need, no noise
    return "\"" + arg + "\"";
}

std::string fitPreviewLine( const std::string &line, std::size_t width )
{
    if( width == 0 )
        return std::string();
    if( line.size() <= width )
        return line;
    if( width == 1 )
        return "~";
    return line.substr( 0, width - 1 ) + "~";
}

} // namespace atui::core
} // namespace atui
