// Implementation of the screenshot tool. See screenshot_tool.h.
#include "tools/screenshot_tool.h"

#include "platform/screen.h"
#include "core/strutil.h"
#include "tools/json_args.h"

#include <stddef.h>   // size_t, without leaning on <string> for it
#include <vector>

namespace atui {
namespace tools {

namespace {

// The one-line shape both the approval prompt and the transcript want.
std::string describe( const std::string &target, const std::string &window,
                      const std::string &path )
{
    std::string out( "screenshot: " );
    out += target;
    if( target == "window" )
    {
        out += ' ';
        if( window.empty() )
            out += "(no window given)";
        else
            out += "'" + window + "'";
    }
    out += " -> ";
    out += path.empty() ? "the next atui_shot_N.bmp" : path.c_str();
    return out;
}

} // anonymous namespace

const char *ScreenshotTool::name() const
{
    return "screenshot";
}

const char *ScreenshotTool::description() const
{
    // The window half is the seam's clause, because the two answers are both true
    // somewhere and not anywhere: X11 reads a window's own pixels, so a covered
    // window does come back whole, while Windows and OS/2 grab the framebuffer and
    // what covers it is what arrives.  One sentence for both was therefore false on
    // half the images whichever sentence it was.
    static const std::string text =
        std::string( "Capture a screenshot and save it as a BMP file. "
                     "target=\"screen\" (the default) takes the whole screen; " )
        + atui::platform::windowCaptureClause(
              atui::platform::windowCaptureKind() )
        + ". Either way a window that shows nothing on this screen -- minimized, "
          "or parked off the edge -- is refused with a reason rather than answered "
          "with a blank file. Use the windows tool to find handles. Optional path "
          "names the output file relative to the working directory; without it "
          "the shot is saved as atui_shot_N.bmp. The result is the saved path and "
          "size: this text-only chat cannot show pictures, so open the file to "
          "look.";
    return text.c_str();
}

const char *ScreenshotTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"target\":{\"type\":\"string\",\"enum\":[\"screen\",\"window\"],"
           "\"description\":\"what to capture (default screen)\"},"
           "\"window\":{\"type\":\"string\",\"description\":"
           "\"window handle or title text, for target=window\"},"
           "\"path\":{\"type\":\"string\",\"description\":"
           "\"output file; .bmp appended when missing\"}"
           "},\"required\":[]}";
}

std::string ScreenshotTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "screenshot: arguments must be a JSON object";

    if( !atui::platform::captureAvailable() )
        return "screenshot: screen capture is not available on this platform";

    std::string target, window, path;
    jsonStringArg( argumentsJson, "target", target );
    // `window` is text or a handle, and a handle written as the number it is stays
    // a handle: the alternative is answering "target=window needs window=..." to a
    // call that named one.
    jsonArgText( argumentsJson, "window", window );
    jsonStringArg( argumentsJson, "path", path );
    if( target.empty() )
        target = "screen";
    path = atui::platform::ensureImagePath( path );
    if( path.empty() )
    {
        path = atui::platform::defaultShotPath();
        if( path.empty() )
            return "screenshot: no free atui_shot_N.bmp name in the working "
                   "directory, and none was given";
    }

    atui::platform::CaptureResult res;
    std::string subject;

    if( target == "screen" )
    {
        subject = "screen";
        res = atui::platform::captureScreen( path );
    }
    else if( target == "window" )
    {
        if( window.empty() )
            return "screenshot: target=window needs window=<handle or "
                   "title text> (the windows tool lists them)";

        std::vector< atui::platform::WindowInfo > list;
        if( !atui::platform::listWindows( list, false ) )
            return "screenshot: could not read the window list to find \'"
                   + window + "\'";

        std::vector< const atui::platform::WindowInfo * > matches;
        atui::platform::findWindows( list, window, matches );

        if( matches.empty() )
            return "screenshot: no window matches \'" + window
                 + "\' (the windows tool lists what is open)";
        if( matches.size() > 1 )
        {
            std::string out = "screenshot: \'" + window + "\' matches "
                + atui::core::toString( (long)matches.size() )
                + " windows; pick one by handle:\n";
            for( size_t i = 0; i < matches.size(); ++i )
                out += matches[ i ]->handle + "  \"" + matches[ i ]->title
                     + "\"\n";
            return out;
        }

        subject = "window " + matches[ 0 ]->handle;
        res = atui::platform::captureWindow( matches[ 0 ]->handle, path );
    }
    else
    {
        return "screenshot: target must be \"screen\" or \"window\"";
    }

    if( !res.ok )
        return "screenshot: " + res.error;

    return "saved " + res.path + " ("
         + atui::core::toString( (long)res.width ) + "x"
         + atui::core::toString( (long)res.height ) + " BMP)";
}

bool ScreenshotTool::requiresApproval() const
{
    return true;
}

PermissionSubject ScreenshotTool::permissionSubject(
    const std::string &argumentsJson ) const
{
    // The picture is the point and the picture is somebody's screen, so this is a
    // desktop act. It used to report an empty subject, which made the prompt's
    // reason "what this tool would do cannot be checked" -- and the alternative it
    // replaced was worse in the other direction: as a path subject, writing inside
    // the project would have answered for the call, and where the file lands says
    // nothing about the fact that the file is a photograph of the display.
    //
    // The path is still carried, because it is what the ask should name: the
    // person deciding is deciding about a file they will be asked to open.
    std::string path;
    jsonStringArg( argumentsJson, "path", path );
    return PermissionSubject( psDesktop, path );
}

std::string ScreenshotTool::approvalSummary(
    const std::string &argumentsJson ) const
{
    std::string target, window, path;
    jsonStringArg( argumentsJson, "target", target );
    jsonArgText( argumentsJson, "window", window );   // as execute reads it
    jsonStringArg( argumentsJson, "path", path );
    if( target.empty() )
        target = "screen";
    path = atui::platform::ensureImagePath( path );
    return describe( target, window, path );
}

std::string ScreenshotTool::callPreview(
    const std::string &argumentsJson ) const
{
    return approvalSummary( argumentsJson );
}

ScreenshotTool g_screenshotTool;

} // namespace atui::tools
} // namespace atui
