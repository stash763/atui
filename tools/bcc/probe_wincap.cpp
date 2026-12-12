/* probe_wincap.cpp -- the desktop seam's Win32 recipe, measured before
 * screen_win.cpp is written.  The OS/2 backend has tools/os2/probe_pmcap.cpp
 * behind it; this is the same argument on this target: the API path runs
 * end to end, the bytes come out oriented, and they are LIVE bytes.
 *
 * Built by tools/bcc/bcc-run.sh probe (console, wine or BCC_NATIVE=1 on
 * the box).  Everything goes to stdout; on the box that is redirected to
 * a file and read back.
 *
 * What it settles, one numbered line each:
 *
 *   1  Screen metrics, primary and virtual.  BC5's headers carry no
 *      SM_*VIRTUALSCREEN names, so the probe passes the documented
 *      numbers and prints what the box answers -- if GetSystemMetrics
 *      says 0 the shipped code must fall back to the primary screen.
 *   2  The capture recipe: GetDC(NULL) -> CreateCompatibleDC ->
 *      CreateCompatibleBitmap -> BitBlt(SRCCOPY) -> GetDIBits at 24 bits
 *      with a NEGATIVE height (top-down).  Row order proven against
 *      ground truth, not assumed: the probe paints its own window half
 *      red (top) and half blue (bottom) and reports which colour it
 *      finds first, top-down.  rc-clean-but-wrong is the failure mode
 *      screen_os2.cpp's header warns about.
 *   3  Liveness: after the probe's window is destroyed, the same
 *      rectangle is grabbed again and the red/blue counts must collapse.
 *   4  Window listing: EnumWindows + visibility + title filter, with
 *      rect, iconic and foreground markers -- the same fields the seam's
 *      WindowInfo carries, so `wins` here can be diffed against
 *      entrydrive's wins and against screen_win.cpp's future output.
 *   5  The record of what user32 exports at RUNTIME (SendInput is in no
 *      BC5 header; the hands seam still has to know what it could reach
 *      through GetProcAddress, and this is the number for the journal).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* BC5's winuser.h (WINVER 0x0400) does not name these; they are the
   documented, never-changed GetSystemMetrics indices. */
#define ATUI_SM_XVIRTUALSCREEN  76
#define ATUI_SM_YVIRTUALSCREEN  77
#define ATUI_SM_CXVIRTUALSCREEN 78
#define ATUI_SM_CYVIRTUALSCREEN 79

static const char *kProbeClass = "atui_wincap_probe";

static unsigned long fnv1a( const unsigned char *p, size_t n )
{
    unsigned long h = 2166136261UL;
    for( size_t i = 0; i < n; ++i )
    {
        h ^= p[ i ];
        h *= 16777619UL;
    }
    return h;
}

/* The probe stands alone -- no src/ headers -- so the RGB buffer is a
   plain malloc'd block and BMP writing is inlined here (the shipped
   backend has platform/bmpout.cpp; a probe must not depend on the tree
   it is measuring the shape of). */
struct RgbBuf
{
    unsigned char *px;   /* w*h*3, top-down, packed */
    int w, h;
};

static void rgbFree( RgbBuf &b ) { free( b.px ); b.px = 0; }

static bool grabScreenBits( int sx, int sy, int w, int h, RgbBuf &out,
                            const char *what, unsigned long &lastErr )
{
    out.px = 0; out.w = w; out.h = h;
    if( w <= 0 || h <= 0 ) { lastErr = 0; return false; }

    HDC hdc = GetDC( NULL );
    if( hdc == NULL ) { lastErr = GetLastError(); return false; }
    HDC mem = CreateCompatibleDC( hdc );
    HBITMAP bm = CreateCompatibleBitmap( hdc, w, h );
    if( mem == NULL || bm == NULL )
    {
        lastErr = GetLastError();
        if( mem ) DeleteDC( mem );
        if( bm ) DeleteObject( bm );
        ReleaseDC( NULL, hdc );
        return false;
    }
    HBITMAP old = (HBITMAP)SelectObject( mem, bm );
    const BOOL brc = BitBlt( mem, 0, 0, w, h, hdc, sx, sy, SRCCOPY );

    const int rowBytes = ( ( w * 3 + 3 ) / 4 ) * 4;
    unsigned char *bits = (unsigned char *)malloc( (size_t)rowBytes * h );
    BITMAPINFO bi;
    memset( &bi, 0, sizeof bi );
    bi.bmiHeader.biSize        = sizeof( BITMAPINFOHEADER );
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h;    /* ask for top-down directly */
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 24;
    bi.bmiHeader.biCompression = BI_RGB;

    const int n = brc ? GetDIBits( mem, bm, 0, (UINT)h, bits, &bi,
                                   DIB_RGB_COLORS ) : 0;
    SelectObject( mem, old );
    DeleteObject( bm );
    DeleteDC( mem );
    ReleaseDC( NULL, hdc );

    if( n == 0 )
    {
        lastErr = GetLastError();
        printf( "    %s: BitBlt=%d GetDIBits=0 (rc-clean path not taken)\n",
                what, (int)brc );
        free( bits );
        return false;
    }
    out.px = (unsigned char *)malloc( (size_t)w * h * 3 );
    for( int y = 0; y < h; ++y )
    {
        const unsigned char *src = bits + (size_t)y * rowBytes;
        unsigned char *dst = out.px + (size_t)y * w * 3;
        for( int x = 0; x < w; ++x )
        {
            dst[ x * 3 + 0 ] = src[ x * 3 + 2 ];   /* B->R */
            dst[ x * 3 + 1 ] = src[ x * 3 + 1 ];
            dst[ x * 3 + 2 ] = src[ x * 3 + 0 ];   /* R->B */
        }
    }
    free( bits );
    lastErr = 0;
    return true;
}

/* Minimal BMP: negative height, so the file rows are the buffer's. */
static bool writeBmp( const char *path, const RgbBuf &b )
{
    FILE *f = fopen( path, "wb" );
    if( f == NULL ) return false;
    const int rowBytes = ( ( b.w * 3 + 3 ) / 4 ) * 4;
    const unsigned long pixels = (unsigned long)rowBytes * b.h;
    unsigned char fh[ 14 ];
    memset( fh, 0, sizeof fh );
    fh[ 0 ] = 'B'; fh[ 1 ] = 'M';
    const unsigned long fileSize = 14 + 40 + pixels;
    memcpy( fh + 2, &fileSize, 4 );
    const unsigned long off = 54;
    memcpy( fh + 10, &off, 4 );
    unsigned char ih[ 40 ];
    memset( ih, 0, sizeof ih );
    unsigned long v;
    v = 40;            memcpy( ih + 0, &v, 4 );
    v = (unsigned long)b.w;  memcpy( ih + 4, &v, 4 );
    v = (unsigned long)( -b.h ); memcpy( ih + 8, &v, 4 );  /* top-down */
    ih[ 12 ] = 1;              /* planes (WORD) */
    ih[ 14 ] = 24;             /* bit count (WORD) */
    if( fwrite( fh, 1, 14, f ) != 14 || fwrite( ih, 1, 40, f ) != 40 )
    {
        fclose( f ); return false;
    }
    unsigned char *padRow = (unsigned char *)malloc( rowBytes );
    memset( padRow, 0, rowBytes );
    for( int y = 0; y < b.h; ++y )
    {
        /* rows already packed 3*w; pad only when needed */
        if( ( rowBytes - b.w * 3 ) > 0 )
            memcpy( padRow, b.px + (size_t)y * b.w * 3, (size_t)b.w * 3 );
        const unsigned char *row = ( rowBytes > b.w * 3 )
                               ? padRow : b.px + (size_t)y * b.w * 3;
        if( fwrite( row, 1, rowBytes, f ) != (size_t)rowBytes )
        {
            free( padRow ); fclose( f ); return false;
        }
    }
    free( padRow );
    fclose( f );
    return true;
}

static void describe( const char *tag, const RgbBuf &b )
{
    long reds = 0, blues = 0, firstRed = -1, firstBlue = -1, lastRed = -1;
    for( int y = 0; y < b.h; ++y )
        for( int x = 0; x < b.w; ++x )
        {
            const unsigned char *p = b.px + ( (size_t)y * b.w + x ) * 3;
            if( p[ 0 ] > 200 && p[ 1 ] < 60 && p[ 2 ] < 60 )
            {
                ++reds;
                if( firstRed < 0 ) firstRed = y;
                lastRed = y;
            }
            else if( p[ 2 ] > 200 && p[ 0 ] < 60 && p[ 1 ] < 60 )
            {
                ++blues;
                if( firstBlue < 0 ) firstBlue = y;
            }
        }
    printf( "  %s: %dx%d fnv=%08lx reds=%ld firstRedRow=%ld lastRedRow=%ld "
            "blues=%ld firstBlueRow=%ld\n",
            tag, b.w, b.h, fnv1a( b.px, (size_t)b.w * b.h * 3 ),
            reds, firstRed, lastRed, blues, firstBlue );
}

/* ------------------------------------------------------------------ */
/* the ground-truth window                                             */

static LRESULT CALLBACK probeProc( HWND hwnd, UINT msg, WPARAM wp,
                                   LPARAM lp )
{
    if( msg == WM_PAINT )
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint( hwnd, &ps );
        RECT rc;
        GetClientRect( hwnd, &rc );
        const int mid = rc.top + ( rc.bottom - rc.top ) / 2;
        HBRUSH red = CreateSolidBrush( RGB( 255, 0, 0 ) );
        HBRUSH blue = CreateSolidBrush( RGB( 0, 0, 255 ) );
        RECT top = { rc.left, rc.top, rc.right, mid };
        RECT bot = { rc.left, mid, rc.right, rc.bottom };
        FillRect( dc, &top, red );
        FillRect( dc, &bot, blue );
        DeleteObject( red );
        DeleteObject( blue );
        EndPaint( hwnd, &ps );
        return 0;
    }
    if( msg == WM_DESTROY )
    {
        PostQuitMessage( 0 );
        return 0;
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static void pump( int ms )
{
    const DWORD end = GetTickCount() + (DWORD)ms;
    while( (LONG)( GetTickCount() - end ) < 0 )
    {
        MSG m;
        while( PeekMessageA( &m, NULL, 0, 0, PM_REMOVE ) )
        {
            TranslateMessage( &m );
            DispatchMessageA( &m );
        }
        Sleep( 20 );
    }
}

/* ------------------------------------------------------------------ */
/* window listing                                                      */

struct EnumCtx { int total; int kept; };

static BOOL CALLBACK enumProc( HWND hwnd, LPARAM lp )
{
    EnumCtx &ctx = *(EnumCtx *)lp;
    ++ctx.total;
    if( !IsWindowVisible( hwnd ) )
        return TRUE;
    const int tl = GetWindowTextLengthA( hwnd );
    if( tl <= 0 )
        return TRUE;
    char title[ 128 ];
    GetWindowTextA( hwnd, title, (int)sizeof title );
    char cls[ 64 ];
    cls[ 0 ] = '\0';
    GetClassNameA( hwnd, cls, (int)sizeof cls );
    RECT rc;
    GetWindowRect( hwnd, &rc );
    printf( "  0x%08lx  x=%ld y=%ld w=%ld h=%ld %s%s  [%s] %s\n",
            (unsigned long)(size_t)hwnd,
            (long)rc.left, (long)rc.top,
            (long)( rc.right - rc.left ), (long)( rc.bottom - rc.top ),
            IsIconic( hwnd ) ? "ICONIC " : "",
            GetForegroundWindow() == hwnd ? "ACTIVE" : "",
            cls, title );
    ++ctx.kept;
    return TRUE;
}

/* ------------------------------------------------------------------ */

int main( int argc, char **argv )
{
    (void)argc; (void)argv;
    unsigned long e = 0;

    printf( "== probe_wincap: %s, WINVER=%04x, borlandc=%x\n",
            "console", WINVER, __BORLANDC__ );

    /* 1: metrics */
    const int cx = GetSystemMetrics( SM_CXSCREEN );
    const int cy = GetSystemMetrics( SM_CYSCREEN );
    const int vx = GetSystemMetrics( ATUI_SM_XVIRTUALSCREEN );
    const int vy = GetSystemMetrics( ATUI_SM_YVIRTUALSCREEN );
    const int cvx = GetSystemMetrics( ATUI_SM_CXVIRTUALSCREEN );
    const int cvy = GetSystemMetrics( ATUI_SM_CYVIRTUALSCREEN );
    printf( "metrics: primary %dx%d virtual x=%d y=%d w=%d h=%d\n",
            cx, cy, vx, vy, cvx, cvy );

    /* 2: whole screen */
    RgbBuf shot;
    if( grabScreenBits( 0, 0, cx, cy, shot, "screen", e ) )
    {
        printf( "screen capture: ok (fnv below)\n" );
        describe( "screen", shot );
        writeBmp( "cap_probe_screen.bmp", shot );
        rgbFree( shot );
    }
    else
        printf( "screen capture: FAILED err=%lu\n", e );

    /* the ground-truth window */
    WNDCLASSA wc;
    memset( &wc, 0, sizeof wc );
    wc.lpfnWndProc = probeProc;
    wc.hInstance = GetModuleHandleA( NULL );
    wc.hCursor = LoadCursorA( NULL, (LPCSTR)IDC_ARROW );
    wc.hbrBackground = (HBRUSH)GetStockObject( WHITE_BRUSH );
    wc.lpszClassName = kProbeClass;
    if( !RegisterClassA( &wc ) )
        printf( "probe window: RegisterClass failed err=%lu\n",
                GetLastError() );
    HWND hwnd = NULL;
    if( wc.lpszClassName )
        hwnd = CreateWindowExA( WS_EX_TOPMOST, kProbeClass,
                                "wincap probe", WS_OVERLAPPEDWINDOW,
                                120, 80, 340, 260,
                                NULL, NULL, wc.hInstance, NULL );
    if( hwnd == NULL )
        printf( "probe window: CreateWindow failed err=%lu\n",
                GetLastError() );
    if( hwnd != NULL )
    {
        ShowWindow( hwnd, SW_SHOWNORMAL );
        UpdateWindow( hwnd );
        pump( 600 );

        RECT rc;
        GetWindowRect( hwnd, &rc );
        printf( "probe window: 0x%08lx rect x=%ld y=%ld w=%ld h=%ld\n",
                (unsigned long)(size_t)hwnd,
                (long)rc.left, (long)rc.top,
                (long)( rc.right - rc.left ), (long)( rc.bottom - rc.top ) );

        /* the captureWindow path: clamp rect to the virtual desktop
           (falling back to primary where metrics answer 0), grab */
        int minX = vx ? vx : 0, minY = vy ? vy : 0;
        int maxX = ( vx && cvx ) ? vx + cvx : cx;
        int maxY = ( vy && cvy ) ? vy + cvy : cy;
        long x0 = rc.left < minX ? minX : rc.left;
        long y0 = rc.top < minY ? minY : rc.top;
        long x1 = rc.right > maxX ? maxX : rc.right;
        long y1 = rc.bottom > maxY ? maxY : rc.bottom;
        RgbBuf win;
        if( grabScreenBits( (int)x0, (int)y0, (int)( x1 - x0 ),
                            (int)( y1 - y0 ), win, "window", e ) )
        {
            describe( "window", win );
            writeBmp( "cap_probe_window.bmp", win );
            rgbFree( win );
        }
        else
            printf( "window capture: FAILED err=%lu\n", e );

        /* 4a: the listing with our own titled window up -- the filter
           must keep a window this probe can see. */
        {
            EnumCtx ctx = { 0, 0 };
            EnumWindows( (BOOL (CALLBACK *)())enumProc, (LPARAM)&ctx );
            printf( "enumerate-with-probe: %d seen, %d kept\n",
                    ctx.total, ctx.kept );
        }

        /* 3: destroy and re-grab the same rectangle: live or cached? */
        DestroyWindow( hwnd );
        pump( 300 );
        RgbBuf after;
        if( grabScreenBits( (int)x0, (int)y0, (int)( x1 - x0 ),
                            (int)( y1 - y0 ), after, "after", e ) )
        {
            describe( "after-destroy", after );
            rgbFree( after );
        }
        else
            printf( "after capture: FAILED err=%lu\n", e );
    }

    /* 4: what a listing would say */
    EnumCtx ctx = { 0, 0 };
    /* BC5's winuser.h declares the callback with an empty parameter
       list (K&R era), so the conversion has to be said out loud. */
    EnumWindows( (BOOL (CALLBACK *)())enumProc, (LPARAM)&ctx );
    printf( "enumerate-final: %d windows seen, %d kept (visible with a title)\n",
            ctx.total, ctx.kept );

    /* 5: runtime record for the hands seam */
    HMODULE u32 = GetModuleHandleA( "user32" );
    if( u32 == NULL ) u32 = LoadLibraryA( "user32" );
    const char *names[] = { "SendInput", "mouse_event", "keybd_event",
                            "SetForegroundWindow", "GetGUIThreadInfo" };
    for( int i = 0; i < 5; ++i )
        printf( "user32!%s: %s\n", names[i],
                GetProcAddress( u32, names[i] ) ? "present" : "ABSENT" );

    printf( "== probe_wincap done\n" );
    fflush( stdout );
    return 0;
}
