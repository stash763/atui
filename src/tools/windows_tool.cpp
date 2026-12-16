// Implementation of the windows tool. See windows_tool.h.
#include "tools/windows_tool.h"

#include "platform/screen.h"
#include "core/strutil.h"
#include "tools/json_args.h"

namespace atui {
namespace tools {

const char *WindowsTool::name() const
{
    return "windows";
}

const char *WindowsTool::description() const
{
    // Built once, from what this seam says it can see.  The two halves used to be
    // one sentence promising ACTIVE and iconic markers on every platform, and on
    // OS/2 PM that sentence was false for every window in the list: PM's focus
    // query is Warp 4, so screen_os2.cpp leaves both flags false, and a model
    // reading "ACTIVE marks the focused window" over a list with no ACTIVE
    // concludes nothing has the keyboard.  The clause is a function of the seam's
    // answer -- see windowStateClause() -- because the images where the answer is
    // false ship no test suite, and this is the shape the one image with a suite
    // can assert both ways.
    static const std::string text =
        std::string( "List the desktop's top-level windows: handle, screen "
                     "position and size, title, resource class; " )
        + atui::platform::windowStateClause( atui::platform::windowStateKnown() )
        + " Use this to find a window to capture with the screenshot tool, or to "
          "confirm an application opened. Pass children=true to also list each "
          "window's child windows, one level deep. A listing is capped, and says "
          "so when it hits the cap. Handles round-trip into the screenshot "
          "tool's window argument. Nothing here waits: when the windows you are "
          "after may not be open yet, or should be gone, the wait that ends when "
          "that is true is a call of its own.";
    return text.c_str();
}

const char *WindowsTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"children\":{\"type\":\"boolean\",\"description\":"
           "\"include each window's child windows (one level)\"}"
           "},\"required\":[]}";
}

std::string WindowsTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "windows: arguments must be a JSON object";

    if( !atui::platform::windowsAvailable() )
        return "windows: window listing is not available on this platform";

    bool children = false;
    jsonBoolArg( argumentsJson, "children", children );

    std::vector< atui::platform::WindowInfo > list;
    bool cutOff = false;
    if( !atui::platform::listWindows( list, children, &cutOff ) )
        return "windows: could not read the window list";

    if( list.empty() )
        return "windows: no windows found";

    std::string out;
    out += atui::core::toString( (long)list.size() ) + " top-level window(s):\n";
    out += atui::platform::formatWindows( list );
    // The cap is in the middle of the seam, and this is the only place a reader
    // of the list can be told that the list is not the desktop.
    out += atui::platform::listingShortfallNote( cutOff );
    return out;
}

WindowsTool g_windowsTool;

} // namespace atui::tools
} // namespace atui
