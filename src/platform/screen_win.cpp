// The desktop seam on Windows: the BitBlt/GetDIBits recipe, measured on
// both hosts this port runs on before a line of this was written.
//
// Compiled under ATUI_HAVE_WIN_DESKTOP -- the mark the era image's build
// carries (tools/bcc/bcc-run.sh gui-app passes it, and CMake defines it
// for WIN32) -- with screen_none.cpp's guard excluding itself when the
// mark is present, so exactly one backend answers.  A Windows without a
// graphical session (a service, a headless box) is not compiled away:
// the calls answer with errors there, and the error text says what the
// desktop refused.
//
// What the probe (tools/bcc/probe_wincap.cpp) settled on 2026-12-11 on
// the Windows 10 x86 box and on wine, and what this file therefore
// assumes:
//
//   * GetDC(NULL) -> CreateCompatibleDC -> CreateCompatibleBitmap ->
//     BitBlt(SRCCOPY) -> GetDIBits at 24 bits, end to end, both hosts.
//     The source is the screen DC and the window contributes only its
//     rectangle -- the same framebuffer truth screen_os2.cpp records,
//     with the same consequence: what overlaps the window is what gets
//     captured, and that is what a screenshot means.
//   * Asking GetDIBits with a NEGATIVE biHeight yields top-down rows
//     directly.  This is proven, not assumed: the probe paints its own
//     window half red (top) and half blue (bottom) and the captured
//     buffer came back red rows 31..140, blue from 141 -- on the box
//     and on wine alike.  rc-clean-but-wrong is the failure mode this
//     port keeps meeting, and a ground-truth picture is the only thing
//     that tells them apart.
//   * The bytes are live: destroying the probe's window and re-grabbing
//     the same rectangle collapsed the red and blue counts to zero.
//   * A 24-bit request converts whatever depth the display runs at:
//     both hosts served the DIB at 24 without being asked twice.  (No
//     DIBSECTION, no CreateDIBSection -- the era headers declare it,
//     but GetDIBits was the shorter path that measured clean.)
//   * BC5's headers (WINVER 0x0400) do not name the virtual-desktop
//     GetSystemMetrics indices; they are passed as the documented
//     numbers.  Both hosts answered them (0,0 + primary size on each);
//     where a system answers 0 the code falls back to the primary
//     screen, which is what the clamp on the old OS/2 backend used
//     anyway.
//   * Titles come back in the ANSI code page (GetWindowTextA).  Non-
//     ASCII reaches the transcript as code-page bytes, marked raw --
//     same honesty as PM's WinQueryWindowText, and the probe recorded
//     it: one title's non-ASCII byte arrived as "?" on the box.
//   * Minimized windows still answer IsWindowVisible: the listing
//     keeps them and marks them iconic (measured: an iconic window
//     parked at -32000,-32000), and captureWindow refuses them with the
//     reason, as on OS/2.
//
// Coordinates: Win32 counts from the top-left already, which is what the
// seam means, so there is no conversion here at all -- after PM, that
// absence is worth stating.
//
// C++98, standard library plus <windows.h>.
#include "platform/screen.h"
#include "platform/bmpout.h"
#include "core/strutil.h"      // clearAll: Borland has no clear()

#if defined( ATUI_HAVE_WIN_DESKTOP )

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace atui {
namespace platform {

namespace {

// The virtual-desktop metrics BC5's winuser.h does not name; these are
// the documented, never-changed indices.  Measured answering on the
// Windows 10 box and on wine 10 (probe_wincap.cpp, 2026-12-11).
#define ATUI_SM_XVIRTUALSCREEN  76
#define ATUI_SM_YVIRTUALSCREEN  77
#define ATUI_SM_CXVIRTUALSCREEN 78
#define ATUI_SM_CYVIRTUALSCREEN 79

std::string handleOf( HWND hwnd )
{
    char buf[ 24 ];
    std::snprintf( buf, sizeof buf, "0x%lx", (unsigned long)( size_t )hwnd );
    return std::string( buf );
}

HWND handleTo( const std::string &handle, bool &ok )
{
    ok = false;
    const char *s = handle.c_str();
    if( s[ 0 ] == '0' && ( s[ 1 ] == 'x' || s[ 1 ] == 'X' ) )
        s += 2;
    char *end = 0;
    const unsigned long v = std::strtoul( s, &end, 16 );
    if( end == s || *end != '\0' )
        return 0;
    ok = true;
    return (HWND)( size_t )v;
}

std::string lastErrorText( const char *what )
{
    char buf[ 64 ];
    std::snprintf( buf, sizeof buf, "%s failed (err %lu)",
                   what, (unsigned long)GetLastError() );
    return std::string( buf );
}

// The recipe, one rectangle of the framebuffer out as top-down packed
// RGB.  The 24-bit request lets Windows convert from whatever depth
// the display runs at; rows come back DWORD-aligned, so the copy to
// the packed buffer drops the padding.
bool grabScreenBits( int sx, int sy, int w, int h,
                     std::vector<unsigned char> &rgb,
                     int &outW, int &outH, std::string &err )
{
    outW = 0;
    outH = 0;
    if( w <= 0 || h <= 0 )
    {
        err = "nothing to capture in a rectangle with no pixels";
        return false;
    }

    const HDC hdc = GetDC( NULL );
    if( hdc == NULL )
    {
        err = lastErrorText( "GetDC(NULL) -- is this an interactive "
                             "desktop session at all" );
        return false;
    }
    const HDC mem = CreateCompatibleDC( hdc );
    const HBITMAP bm = CreateCompatibleBitmap( hdc, w, h );
    if( mem == NULL || bm == NULL )
    {
        err = lastErrorText( "the memory bitmap the capture needs" );
        if( mem != NULL ) DeleteDC( mem );
        if( bm != NULL ) DeleteObject( bm );
        ReleaseDC( NULL, hdc );
        return false;
    }
    const HGDIOBJ old = SelectObject( mem, bm );
    const BOOL brc = BitBlt( mem, 0, 0, w, h, hdc, sx, sy, SRCCOPY );

    BITMAPINFO bi;
    std::memset( &bi, 0, sizeof bi );
    bi.bmiHeader.biSize        = sizeof( BITMAPINFOHEADER );
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h;   // top-down: proven, see the top
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 24;
    bi.bmiHeader.biCompression = BI_RGB;

    const int rowBytes = ( ( w * 3 + 3 ) / 4 ) * 4;
    bool ok = false;
    std::vector<unsigned char> bits;
    if( brc )
    {
        bits.resize( (size_t)rowBytes * (size_t)h );
        const int n = GetDIBits( mem, bm, 0, (UINT)h, &bits[ 0 ], &bi,
                                 DIB_RGB_COLORS );
        if( n == 0 )
            err = lastErrorText( "GetDIBits on the captured rectangle" );
        else
        {
            rgb.resize( (size_t)w * (size_t)h * 3 );
            for( int y = 0; y < h; ++y )
            {
                const unsigned char *src = &bits[ 0 ] + (size_t)y * rowBytes;
                unsigned char *dst = &rgb[ 0 ]
                                   + (size_t)y * (size_t)w * 3;
                for( int x = 0; x < w; ++x )
                {
                    dst[ x * 3 + 0 ] = src[ x * 3 + 2 ];   // B -> R
                    dst[ x * 3 + 1 ] = src[ x * 3 + 1 ];
                    dst[ x * 3 + 2 ] = src[ x * 3 + 0 ];   // R -> B
                }
            }
            outW = w;
            outH = h;
            ok = true;
        }
    }
    else
        err = lastErrorText( "BitBlt from the screen" );

    SelectObject( mem, old );
    DeleteObject( bm );
    DeleteDC( mem );
    ReleaseDC( NULL, hdc );
    return ok;
}

// The desktop's extent for clamping: the virtual desktop where the
// metrics answer (measured both hosts), the primary screen otherwise.
void desktopBounds( int &x0, int &y0, int &x1, int &y1 )
{
    const int vx = GetSystemMetrics( ATUI_SM_XVIRTUALSCREEN );
    const int vy = GetSystemMetrics( ATUI_SM_YVIRTUALSCREEN );
    const int vw = GetSystemMetrics( ATUI_SM_CXVIRTUALSCREEN );
    const int vh = GetSystemMetrics( ATUI_SM_CYVIRTUALSCREEN );
    if( vw > 0 && vh > 0 )
    {
        x0 = vx;
        y0 = vy;
        x1 = vx + vw;
        y1 = vy + vh;
        return;
    }
    x0 = 0;
    y0 = 0;
    x1 = GetSystemMetrics( SM_CXSCREEN );
    y1 = GetSystemMetrics( SM_CYSCREEN );
}

void fillWindow( HWND hwnd, WindowInfo &info )
{
    RECT rc;
    GetWindowRect( hwnd, &rc );
    info.handle = handleOf( hwnd );
    info.x = (int)rc.left;
    info.y = (int)rc.top;
    info.w = (int)( rc.right - rc.left );
    info.h = (int)( rc.bottom - rc.top );

    char title[ 128 ];
    title[ 0 ] = '\0';
    GetWindowTextA( hwnd, title, (int)sizeof title - 1 );
    title[ sizeof title - 1 ] = '\0';
    info.title = title;

    char cls[ 64 ];
    cls[ 0 ] = '\0';
    GetClassNameA( hwnd, cls, (int)sizeof cls - 1 );
    cls[ sizeof cls - 1 ] = '\0';
    info.cls = cls;

    info.active = ( GetForegroundWindow() == hwnd );
    info.iconic = ( IsIconic( hwnd ) != 0 );
}

struct ChildCtx
{
    std::vector<WindowInfo> *into;
    int kept;
    bool cutOff;    // the child chain still had entries when the cap stopped it
};

BOOL CALLBACK childProc( HWND hwnd, LPARAM lp )
{
    ChildCtx &ctx = *(ChildCtx *)lp;
    if( ctx.kept >= kMaxListedChildren )
    {
        // Stopped by the cap, not by anything about this window: what follows in
        // the chain exists and will not be printed, which is the one thing the
        // caller cannot find out for itself.
        ctx.cutOff = true;
        return TRUE;
    }
    if( !IsWindowVisible( hwnd ) )
        return TRUE;
    RECT rc;
    GetWindowRect( hwnd, &rc );
    if( rc.right - rc.left > 0 && rc.bottom - rc.top > 0 )
    {
        WindowInfo info;
        fillWindow( hwnd, info );
        ctx.into->push_back( info );
        ++ctx.kept;
    }
    return TRUE;
}

void appendChildren( HWND hwnd, std::vector<WindowInfo> &into, bool &cutOff )
{
    ChildCtx ctx = { &into, 0, false };
#if defined( __WATCOMC__ )
    // Watcom's winuser.h declares the callback as a typed WNDENUMPROC, so
    // childProc passes directly and the era cast below is an argument
    // mismatch (E473, measured 2026-12-13).
    EnumChildWindows( hwnd, childProc, (LPARAM)&ctx );
#else
    // BC5's winuser.h declares the callback with an empty parameter
    // list (K&R era), so the conversion has to be said out loud.  The
    // probe measured the pattern; every EnumWindows call needs it.
    EnumChildWindows( hwnd, (BOOL (CALLBACK *)())childProc, (LPARAM)&ctx );
#endif
    cutOff = cutOff || ctx.cutOff;
}

struct EnumCtx
{
    std::vector<WindowInfo> *out;
    bool children;
    // Either cap was reached with the desktop still holding more: windows past
    // the sixtieth-fourth, or children past a window's thirty-second.  The only
    // way anyone reading the list can tell "not there" from "not printed".
    bool cutOff;
};

BOOL CALLBACK enumProc( HWND hwnd, LPARAM lp )
{
    EnumCtx &ctx = *(EnumCtx *)lp;
    // Stopping here is what makes the shared cap a fact rather than an aspiration:
    // a desktop with two hundred named windows is an ordinary desktop, and the
    // answer is bounded at this point or it is bounded nowhere.  FALSE is how
    // EnumWindows is told to stop -- and because EnumWindows answers FALSE for
    // "failed" too, listWindows tells the two apart by this flag rather than
    // treating its own full stop as an error.
    if( ctx.out->size() >= (size_t)kMaxListedWindows )
    {
        ctx.cutOff = true;
        return FALSE;
    }
    // The same filter the other backends converged on: visible, and
    // worth a line -- a title or a real size.  Windows the user cannot
    // see and cannot name are noise; invisible-but-alive windows that
    // have a name are not, but they show nothing to capture either,
    // and the listing's job is to point at pixels.
    if( !IsWindowVisible( hwnd ) )
        return TRUE;
    if( GetWindowTextLengthA( hwnd ) <= 0 )
        return TRUE;
    RECT rc;
    GetWindowRect( hwnd, &rc );
    if( rc.right - rc.left <= 0 || rc.bottom - rc.top <= 0 )
        return TRUE;

    WindowInfo info;
    fillWindow( hwnd, info );
    if( ctx.children )
        appendChildren( hwnd, info.children, ctx.cutOff );
    ctx.out->push_back( info );
    return TRUE;
}

} // anonymous namespace

bool captureAvailable()
{
    // There is no connection to open: either the session has a display
    // or the capture calls answer with errors, and the probe measured
    // GetSystemMetrics as cheap enough to ask now.
    return GetSystemMetrics( SM_CXSCREEN ) > 0
        && GetSystemMetrics( SM_CYSCREEN ) > 0;
}

bool windowsAvailable()
{
    return captureAvailable();
}

// Both flags are asked of the desktop per window: GetForegroundWindow for the
// one, IsIconic for the other, both older than this image's load floor.  Seen
// working on 2026-12-16 under wine, where the character-mode image's --act
// windows listed its own window ACTIVE next to a notepad and gave the status bar
// as an Edit child -- the first time any Windows listing of this port had an
// ACTIVE marker in it at all.
bool windowStateKnown()
{
    return true;
}

// BitBlt from the screen DC, so a window capture is the screen inside the
// window's rectangle: what covers it is in the shot.  The window's own route on
// Windows would be PrintWindow, which this backend does not call and the tool
// must not promise.
WindowCaptureKind windowCaptureKind()
{
    return kCaptureIsScreenUnderWindow;
}

CaptureResult captureScreen( const std::string &path )
{
    CaptureResult res;
    const int w = GetSystemMetrics( SM_CXSCREEN );
    const int h = GetSystemMetrics( SM_CYSCREEN );
    if( w <= 0 || h <= 0 )
    {
        res.error = "Windows reports no screen to capture";
        return res;
    }

    std::vector<unsigned char> rgb;
    int bw = 0, bh = 0;
    std::string err;
    if( !grabScreenBits( 0, 0, w, h, rgb, bw, bh, err ) )
    {
        res.error = err;
        return res;
    }
    if( !writeBmp24( path, &rgb[ 0 ], bw, bh, err ) )
    {
        res.error = err;
        return res;
    }
    res.ok = true;
    res.path = path;
    res.width = bw;
    res.height = bh;
    return res;
}

CaptureResult captureWindow( const std::string &handle,
                             const std::string &path )
{
    CaptureResult res;
    bool parses = false;
    const HWND hwnd = handleTo( handle, parses );
    if( !parses || !IsWindow( hwnd ) )
    {
        res.error = "no window " + handle + " (closed, or never was)";
        return res;
    }
    if( !IsWindowVisible( hwnd ) )
    {
        res.error = "window " + handle
                  + " is not visible (minimized windows hold nothing "
                    "to capture here)";
        return res;
    }

    RECT rc;
    GetWindowRect( hwnd, &rc );
    // Clamped to the desktop: the source of pixels is the framebuffer,
    // so whatever hangs off the edge has none.  Minimized windows park
    // at -32000 (measured); they survive the clamp as "nothing of it
    // shows", which is the truth.
    int bx0, by0, bx1, by1;
    desktopBounds( bx0, by0, bx1, by1 );
    LONG x0 = rc.left < bx0 ? bx0 : rc.left;
    LONG y0 = rc.top < by0 ? by0 : rc.top;
    LONG x1 = rc.right > bx1 ? bx1 : rc.right;
    LONG y1 = rc.bottom > by1 ? by1 : rc.bottom;
    if( x1 - x0 <= 0 || y1 - y0 <= 0 )
    {
        res.error = "window " + handle
                  + " shows nothing on this screen (off the edge, or "
                    "on another virtual desktop)";
        return res;
    }

    std::vector<unsigned char> rgb;
    int bw = 0, bh = 0;
    std::string err;
    if( !grabScreenBits( (int)x0, (int)y0, (int)( x1 - x0 ),
                         (int)( y1 - y0 ), rgb, bw, bh, err ) )
    {
        res.error = err;
        return res;
    }
    if( !writeBmp24( path, &rgb[ 0 ], bw, bh, err ) )
    {
        res.error = err;
        return res;
    }
    res.ok = true;
    res.path = path;
    res.width = bw;
    res.height = bh;
    return res;
}

bool listWindows( std::vector<WindowInfo> &out, bool children, bool *cutOff )
{
    core::clearAll( out );
    EnumCtx ctx = { &out, children, false };
#if defined( __WATCOMC__ )
    const BOOL enumerated = EnumWindows( enumProc, (LPARAM)&ctx );
#else
    const BOOL enumerated =
        EnumWindows( (BOOL (CALLBACK *)())enumProc, (LPARAM)&ctx );
#endif
    if( !enumerated && !ctx.cutOff )
        return false;   // the enumeration itself failed; the list so
                        // far is not an answer either.  Answering FALSE
                        // because its own callback said stop is the same
                        // return value, and it is not a failure: that is
                        // what ctx.cutOff is for.
    if( cutOff )
        *cutOff = ctx.cutOff;
    return true;
}

} // namespace atui::platform
} // namespace atui

#endif // ATUI_HAVE_WIN_DESKTOP
