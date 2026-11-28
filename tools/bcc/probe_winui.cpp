/* probe_winui.cpp -- what a Windows GUI front for tvision needs, measured.
   ---------------------------------------------------------------------------
   atui has one windowed front today: atuipm.exe on OS/2, whose driver is
   tvision/source/tvision/hardwspm.cpp.  A Windows front is the same job over
   USER32 and GDI: one translation unit that answers the 28 static members of
   THardwareInfo for a window instead of a console, with windowed() answering
   True.  Before that file is written, five things have to be known about this
   compiler and this API, and none of them can be read out of a book:

     1. Does Borland C++ 5.02 compile a Win32 GUI program at all, in the same
        language subset that compiles the rest of the tree?
     2. What does it take to LINK one?  A GUI image wants the window startup
        object and the window subsystem, not the console pair, and the entry
        point is WinMain, which the console main() of atui is not.
     3. Does the result run?  Wine runs the console era build, but a GUI image
        is a different subsystem and a different loader path.
     4. Can a fixed-pitch font give a cell grid the way the PM driver gets one
        from the kernel's AVIO page -- i.e. are tmWidth/tmHeight enough, and is
        the client area then a whole number of cells after a resize?
     5. Does a key press arrive as something tvision can use?  The PM driver
        decodes WM_CHAR into the VIO scan-code table; this measures what Windows
        puts in WM_CHAR's char and scan fields, and what MapVirtualKey says, so
        the driver's key table is written from data and not from hope.

   What it is not: the driver.  Nothing here links against tvision.  It is a
   window that paints a cell grid out of a static buffer, because that one loop
   is what the driver exists to do, and if this runs then every remaining
   question is about TVision's 28 members rather than about Windows.

   Like atuipm, a GUI image has no console to talk into, so everything it
   learns goes into probe_winui.log next to the executable.
*/
#include <windows.h>
#include <stdio.h>
#include <string.h>

static const char kClass[] = "AtuiGuiProbe";
static const char kLog[] = "probe_winui.log";

/* The grid the way the driver holds it: cells, each a character and an
   attribute.  Attribute bit 7 is the "use the system colours inverted" case
   here, which is enough to show both a foreground and a background change. */
struct Cell {
    unsigned char ch;
    unsigned char attr;
};

static Cell gCells[200 * 60];
static int gCols = 0;
static int gRows = 0;
static int gCellW = 0;
static int gCellH = 0;
static int gPaints = 0;
static char gKeyLog[1400];
static int gKeyLen = 0;
static int gChars = 0;
static int gKeysDown = 0;

static FILE *logOpen(void)
{
    return fopen(kLog, "a");
}

static void logSay(const char *fmt, ...)
{
    FILE *f = logOpen();
    if ( !f )
        return;
    fprintf(f, "%s: ", kClass);
    {
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
    }
    fprintf(f, "\n");
    fclose(f);
}

/* The grid content: enough of a picture to see whether a run of cells lands
   where it should.  Row 0 is the inverse-video rule the driver's chrome uses,
   the last row is the attribute ramp, and the rest counts columns. */
static void fillGrid(void)
{
    int x, y;
    for ( y = 0; y < gRows; ++y ) {
        for ( x = 0; x < gCols; ++x ) {
            Cell *c = &gCells[y * gCols + x];
            if ( y == 0 ) {
                c->ch = (unsigned char) (x % 2 ? '=' : ' ');
                c->attr = 0x80;
            } else if ( y == gRows - 1 ) {
                c->ch = (unsigned char) ('0' + (x % 10));
                c->attr = (unsigned char) (x % 8);
            } else {
                c->ch = (unsigned char) ((x + y) % 2 ? '.' : ' ');
                c->attr = 0;
                if ( x == 1 && y == 2 )
                    c->ch = 'a';
            }
        }
    }
}

/* Ask the platform for a fixed-pitch font and take the cell size from it.  A
   driver has no other answer available: the size of a cell is what the font
   says it is. */
static void queryFont(HDC dc)
{
    HFONT font = (HFONT) GetStockObject(SYSTEM_FIXED_FONT);
    TEXTMETRIC tm;
    char face[LF_FACESIZE];
    SelectObject(dc, font);
    GetTextMetrics(dc, &tm);
    gCellW = tm.tmAveCharWidth;
    gCellH = tm.tmHeight;
    /* The name is not in this TEXTMETRIC: BC5's Win32 SDK carries the Windows
       3.1 struct, which has no tmFaceName (measured -- the only place the face
       name appears in this header is OUTLINETEXTMETRIC.otmpFaceName).  Asking
       the DC is the portable answer and works on every target. */
    face[0] = 0;
    GetTextFace(dc, sizeof face, face);
    logSay("font: tmAveCharWidth=%d tmHeight=%d tmPitchAndFamily=0x%02X "
           "tmCharSet=%d face=%s",
           tm.tmAveCharWidth, tm.tmHeight, tm.tmPitchAndFamily, tm.tmCharSet,
           face);
}

static void recomputeGrid(HWND hWnd)
{
    RECT rc;
    HDC dc;
    GetClientRect(hWnd, &rc);
    dc = GetDC(hWnd);
    queryFont(dc);
    ReleaseDC(hWnd, dc);
    if ( gCellW <= 0 || gCellH <= 0 )
        return;
    gCols = (rc.right - rc.left) / gCellW;
    gRows = (rc.bottom - rc.top) / gCellH;
    if ( gCols > 200 )
        gCols = 200;
    if ( gRows > 60 )
        gRows = 60;
    fillGrid();
    logSay("grid %dx%d cells of %dx%d for client %dx%d (leftover %dx%d)",
           gCols, gRows, gCellW, gCellH, rc.right - rc.left, rc.bottom - rc.top,
           (rc.right - rc.left) - gCols * gCellW,
           (rc.bottom - rc.top) - gRows * gCellH);
}

static void paintCells(HWND hWnd, HDC dc)
{
    int x, y;
    RECT rc;
    GetClientRect(hWnd, &rc);
    /* Paint over the whole client area first: an unpainted window shows
       whatever was behind it, which reads exactly like corruption. */
    SetBkColor(dc, RGB(0, 0, 0));
    ExtTextOut(dc, 0, 0, ETO_OPAQUE, &rc, 0, 0, 0);
    SelectObject(dc, GetStockObject(SYSTEM_FIXED_FONT));
    for ( y = 0; y < gRows; ++y ) {
        for ( x = 0; x < gCols; ++x ) {
            Cell *c = &gCells[y * gCols + x];
            if ( c->ch == ' ' )
                continue;
            if ( c->attr & 0x80 ) {
                SetTextColor(dc, RGB(0, 0, 0));
                SetBkColor(dc, RGB(170, 170, 170));
            } else {
                SetTextColor(dc, RGB(170, 170 + (y * 8) % 86, 250));
                SetBkColor(dc, RGB(0, 0, 0));
            }
            {
                char one = (char) c->ch;
                TextOut(dc, x * gCellW, y * gCellH, &one, 1);
            }
        }
    }
    ++gPaints;
}

/* One record per key, and compact, because a GUI image's only mouth is this
   log.  What the driver needs from it: the virtual key Windows reports, the
   character it chose, the hardware scan code, and the modifier state at the
   moment of the event.

   Measured writing this, three things that are not obvious from the docs:
   WM_CHAR carries its scan code in bits 16..23 of lParam, exactly where
   WM_KEYDOWN does, and bits 0..15 are the repeat count -- reading those as a
   scan code answers 1 for every key on the keyboard, which is what a first
   version of this probe reported for H, i and 5.  The virtual key needs no
   mapping at all on WM_KEYDOWN: wParam already is it.  And MapVirtualKey's
   second argument is NOT a boolean -- 0 is MAPVK_VK_TO_VSC, the other way
   round, so mapping a scan code needs 1 (MAPVK_VSC_TO_VK), which is why this
   logs both the map and the wParam. */
static void noteKey(const char *what, unsigned msg, unsigned ch, unsigned vk,
                    LPARAM lP)
{
    unsigned scan = (unsigned) ((lP >> 16) & 0xFF);
    unsigned mods = 0;
    if ( GetKeyState(VK_SHIFT) < 0 )
        mods |= 1;
    if ( GetKeyState(VK_CONTROL) < 0 )
        mods |= 2;
    if ( GetKeyState(VK_MENU) < 0 )
        mods |= 4;
    if ( gKeyLen + 88 < (int) sizeof gKeyLog )
        gKeyLen += sprintf(gKeyLog + gKeyLen, " %s m%u c%02X vk%02X s%u mp%02X x%u |",
                           what, msg, ch, vk, scan,
                           (unsigned) MapVirtualKey(scan, 1 /* MAPVK_VSC_TO_VK */),
                           mods);
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wP, LPARAM lP)
{
    switch ( msg ) {
    case WM_CREATE:
        recomputeGrid(hWnd);
        return 0;

    case WM_SIZE:
        recomputeGrid(hWnd);
        InvalidateRect(hWnd, 0, FALSE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hWnd, &ps);
        paintCells(hWnd, dc);
        EndPaint(hWnd, &ps);
        return 0;
    }

    case WM_KEYDOWN:
        /* Record, then hand it on: swallowing WM_KEYDOWN stops Windows from
           translating it, and no WM_CHAR follows. */
        ++gKeysDown;
        noteKey("kd", msg, 0, (unsigned) wP, lP);
        return DefWindowProc(hWnd, msg, wP, lP);

    case WM_CHAR:
        ++gChars;
        noteKey("ch", msg, (unsigned) wP, 0, lP);
        if ( (char) wP == 'q' )
            PostQuitMessage(0);
        return 0;

    case WM_SYSKEYDOWN:
        noteKey("sk", msg, 0, (unsigned) wP, lP);
        return DefWindowProc(hWnd, msg, wP, lP);

    case WM_SYSCHAR:
        /* Alt+letter arrives here, and the driver's menu hot keys are the
           first thing in atui that reads them. */
        noteKey("sc", msg, (unsigned) wP, 0, lP);
        return 0;

    case WM_LBUTTONDOWN:
        if ( gKeyLen + 80 < (int) sizeof gKeyLog )
            gKeyLen += sprintf(gKeyLog + gKeyLen,
                               " click cell %dx%d keys=0x%04X |",
                               gCellW ? (int) (LOWORD(lP) / (UINT) gCellW) : -1,
                               gCellH ? (int) (HIWORD(lP) / (UINT) gCellH) : -1,
                               (unsigned) wP);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProc(hWnd, msg, wP, lP);
    }
}

/* Measured, and both Win32 habits have to be said at once here.  With -tW the
   bcc32 driver pre-declares WinMain as __stdcall, so a plain-cdecl definition
   is a "Type mismatch in redeclaration"; and the bare stdcall form every
   Windows book gives links too, because -tW makes the driver pass the entry by
   the decorated name.  What does NOT work is the hand-written link: linking
   c0w32.obj directly, without -tW, looks for the undecorated 'WinMain' (tdump
   C:\BC5\LIB\c0w32.obj, EXTDEF 1), so a stdcall definition is unresolved there.
   extern "C" is written because a C++-mangled entry is wrong on both paths.
*/
extern "C" int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd,
                                int nShow)
{
    WNDCLASS wc;
    MSG m;
    HWND hWnd;
    DWORD t0 = GetTickCount();

    (void) hPrev;
    (void) lpCmd;
    logSay("start: WinMain reached, nShow=%d", nShow);

    /* waitForEvents(timeoutMs) is the member a TVision application blocks in,
       and a windowed front cannot block the way a console read does: it has to
       wait for input messages and still wake on a timer.  That primitive is
       MsgWaitForMultipleObjects, measured here that it is in this SDK, links
       against its import library, and actually waits -- with no handles and a
       50 ms timeout the answer should be WAIT_TIMEOUT (258) about that long
       after the call. */
    {
        DWORD t = GetTickCount();
        DWORD r = MsgWaitForMultipleObjects(0, 0, FALSE, 50, QS_ALLINPUT);
        logSay("MsgWaitForMultipleObjects -> %lu after %lu ms (258 = WAIT_TIMEOUT)",
               (unsigned long) r, (unsigned long) (GetTickCount() - t));
    }

    memset(&wc, 0, sizeof wc);
    /* CS_KBTABLES is named CS_KEYCVTWINDOW in this header (same bit, 0x0004,
       under its Windows 3.1 name); it asks Windows to load a keyboard table
       for the class, which a text front does not want -- the driver decodes
       WM_CHAR itself.  So: no key-table flag at all. */
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH) GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = kClass;
    if ( !RegisterClass(&wc) ) {
        logSay("RegisterClass failed, error %lu", GetLastError());
        return 1;
    }

    hWnd = CreateWindow(kClass, "atui win32 gui probe",
                        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                        640, 400, 0, 0, hInst, 0);
    if ( !hWnd ) {
        logSay("CreateWindow failed, error %lu", GetLastError());
        return 2;
    }

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while ( GetMessage(&m, 0, 0, 0) ) {
        TranslateMessage(&m);
        DispatchMessage(&m);
    }

    logSay("exit after %lu ms, %d paints, %d keys down, %d chars, keys:%s",
           (unsigned long) (GetTickCount() - t0), gPaints, gKeysDown, gChars,
           gKeyLen ? gKeyLog : (const char *) " none");
    return (int) m.wParam;
}
