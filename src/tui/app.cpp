// Bare atui TUI shell (M0/M1/M2): menu bar, status line, About dialog, exit,
// and an AI chat window (transcript + input line).
//
// TVision classes live in the global namespace; atui code lives in atui::tui.
// The Uses_* macros must precede the tv.h include; they gate which TVision
// classes are pulled in.
//
// The init* functions are static (invoked by TProgInit during TVision init),
// so the chat widgets live in module-level state and are owned by the single
// TApp instance.
#define Uses_TKeys
#define Uses_TApplication
#define Uses_TProgram
#define Uses_TEvent
#define Uses_THardwareInfo       // only for getTickCountMs(), in the debug log below
#define Uses_TRect
#define Uses_TView
#define Uses_TGroup
#define Uses_TMenuBar
#define Uses_TSubMenu
#define Uses_TMenuItem
#define Uses_TMenu
#define Uses_TLabel
#define Uses_TStatusLine
#define Uses_TStatusDef
#define Uses_TStatusItem
#define Uses_TDialog
#define Uses_TButton
#define Uses_TStaticText
#define Uses_TRadioButtons
#define Uses_TCheckBoxes
#define Uses_TSItem
#define Uses_TDeskTop
#define Uses_TBackground
#define Uses_TTerminal
#define Uses_TTextDevice
#define Uses_TScroller
#define Uses_TInputLine
#define Uses_TScrollBar
#define Uses_TListBox
#define Uses_TStringCollection
#define Uses_TTimer
#define Uses_TScreen
#include <cstdio>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

#include <tvision/tv.h>

#include "app.h"
#include "core/ai.h"
#include "core/cells.h"          // displayWidth/clipToColumns: a row is measured in columns
#include "tui/ascii_fold.h"
#include "core/journal.h"
#include "core/signals.h"
#include "core/strutil.h"      // Fmt and toString: Watcom has no std::ostringstream
#include "core/hostenv.h"      // agentPrompts: Options > Prompts
#include "core/promptfile.h"   // openPromptsEditor: the Edit button
#include "tui/theme.h"
#include "tui/md_style.h"
#include "tui/pmdialogs.h"
#include "tui/sessions.h"
#include "tui/markdown.h"
#include "tui/thinking.h"
#include "tui/wrap.h"
#include "net/provider.h"
#include "settings/settings.h"
#include "tools/permissions.h"
#include "tools/run_command_tool.h"      // the command timeout field reads it

#ifdef ATUI_HAVE_NETWORK
#include "net/chat_turn.h"
#include "net/turn_queue.h"
#include "core/thread.h"
#include "net/models.h"
#include "net/permission_judge.h"
#include "tools/approval.h"
#endif

#include <vector>

/* The seam for a windowed front's native dialogs (src/tui/pmdialogs.h):
   null everywhere the PM driver does not exist, which is every console
   front; pmdlg.cpp installs its kit when the PM window is born.  Global,
   not namespace-scope: the header declares it global and the driver reads
   it there -- anything else is two variables wearing one name. */
const PmDialogs *gPmDialogs = 0;

namespace atui {
namespace tui {

using atui::core::String;

// Command ids. cm* are TVision's, Cmd* are ours. The "Switch model" dropdown
// uses a range: the command encodes the index of the picked provider, whose
// configured model comes with it.
enum { CmdHelp = 1000, CmdTheme = 1004, CmdProviders = 1003,
       CmdSettings = 1005, CmdUndo = 1006,
       CmdSwitchModel = 1007,      // the model list as a dialog (windowed front)
       CmdPrompts = 1008,          // Options > Prompts: the agent's words
       CmdSessions = 1009,         // File > Sessions: the conversations
       CmdPromptEdit = 1010,       // the dialog's own buttons
       CmdPromptReload = 1011,
       CmdSessNew = 1012,          // ditto, for the sessions box
       CmdSessRename = 1013,
       CmdSessDelete = 1014,
       CmdRefreshModels = 2000,
       CmdSwitchModelBase = 2200,  // + provider index
       CmdSessionBase = 2300 };    // + session seat, the Sessions menu

// Guard on the size of the generated dropdown (the command range above).
const int kMaxSwitchModels = 40;

class TranscriptView;   // defined below; used via pointer in the globals
class PromptInput;      // defined below; used via pointer in the globals

namespace {
    TranscriptView *g_transcript_ = 0;
    PromptInput *g_prompt_ = 0;
    TScrollBar *g_vBar_ = 0;
    atui::core::ChatModelStub *g_stub_ = 0;

    // `--ask`: the first message, submitted once the prompt exists. Consumed in
    // run_app(), before the loop starts, and then emptied so a restart of the desk
    // cannot ask twice.
    std::string g_startupMessage;
    String g_history_;

    // Sessions: the transcripts and conversations a person switches
    // between.  The store holds titles and blocks; the turns it points
    // at belong to the app -- made on a session's first message, freed
    // on its deletion and at TApp's death (see tui/sessions.h).
    atui::tui::SessionStore g_sessions_;

    // Desktop rect (saved so the transcript + prompt can reflow together).
    int g_dX1 = 0, g_dY1 = 0, g_dX2 = 0, g_dY2 = 0;

    // Provider/model pickers: the "Switch model" menu-bar dropdown (rebuilt
    // from the provider store) and the status-line item showing the active
    // "provider | model".
    TSubMenu *g_switchModelMenu_ = 0;
    // The Sessions dropdown, same trick as the model dropdown: one
    // TSubMenu whose menu is rebuilt whenever the store changes, so
    // the menu shows the conversations that exist, not a promise to
    // go look for them.
    TSubMenu *g_sessionsMenu_ = 0;
    TStatusItem *g_statusProvider_ = 0;
    TStatusItem *g_statusPermission_ = 0;

    // The scripted exit: ATUI_QUIT_AFTER_MS, and the first tick seen, which is what
    // the deadline is measured from (see quitAfterMs_()).  Outside the network block
    // below, because leaving is not a network feature -- the configuration that cannot
    // chat still has to be quittable, and that is what this is for.
    unsigned long g_quitAfterMs_  = 0;
    unsigned long g_firstTickMs_  = 0;

    // M2 streaming state (only used when ATUI_HAVE_NETWORK).
#ifdef ATUI_HAVE_NETWORK
    // One chat turn, the queue it reports through, and -- where the platform has
    // one -- the stack it runs on.
    //
    // The division is deliberate and it is the whole design of this file: the
    // ChatTurn is touched by exactly one thread at a time (the worker when there is
    // one, this one otherwise), and the only thing the UI thread reads is the queue.
    // The approval answer goes back through the queue for the same reason: calling
    // `answerApproval()` from here would be the UI reaching into an object the worker
    // is stepping.
    atui::net::ChatTurn  *g_turn_  = 0;
    atui::net::TurnQueue  g_queue_;

    // The stack a turn runs on while one is running, or nothing.  `running()` is also
    // how "busy" is answered when the user types during a turn.
    atui::core::Thread    g_turnThread_;

    // Set while the timer is pumping -- stepping, draining records into the
    // transcript, or showing the approval dialog, which runs a nested event loop with
    // the 50ms timer still firing underneath it.  Without this, that dialog re-enters
    // the pump that opened it.
    bool g_inStep_ = false;
#endif

    // Debug event log (only when built with ATUI_DEBUG_KEYS).
#ifdef ATUI_DEBUG_KEYS
    std::ofstream g_keylog;
#endif
}

// ATUI_TURN_DEBUG=1 writes one line per interesting event to stderr, with four kinds:
// `ask` (a question was accepted), `drive` (the state machine was stepped, from
// whichever stack owns it in this build), `tick` (tvision delivered a timer event) and
// `pump` (the drain-and-draw pass ran, with the two guards reported as extra numbers
// rather than silently returning early).  It exists because on a target whose terminal
// eats keystrokes the screen cannot be asked the questions that matter when a turn
// appears to hang: *is the pump running at all*, *is the turn advancing*, and -- since
// a worker thread made those two independent -- *is the UI being woken*.  Each
// combination has a different fix, and on the OS/2 box the answers were the whole
// diagnosis: 129 drives in the first eight seconds and no tick for 317, which is a
// waiting UI thread rather than a stalled network.
//
// Written to stderr because that is where `atui.exe 2>turn.dbg` puts it, and the file
// comes off the box over FTP without touching the console.  Fetch it after the process
// exits: HPFS reports a file's last committed size, so a mid-run fetch sees a prefix no
// matter how often the log is flushed.  The timestamp is whole seconds: enough to see a
// rate.
// Milliseconds, from tvision's own clock -- the same one its timer queue reads, so a
// duration measured here can be set against the tick rate without two clocks having to
// agree about anything. Debug use only.
static unsigned long nowMs_()
{
    return (unsigned long) THardwareInfo::getTickCountMs();
}

static void turnDebug_( const char *what, long a, long b )
{
    static const char *on = std::getenv( "ATUI_TURN_DEBUG" );
    if( !on || !*on || *on == '0' )
        return;
    static long n = 0;
    // Milliseconds, not whole seconds: the gap between two tick lines is the thing a
    // cpu complaint turns on, and at one-second resolution every tick in a slow second
    // looks identical and a 60 ms handler is invisible.  `a=` and `b=` rather than
    // `busy=` and `n=` because the two fields mean something different per kind.
    std::fprintf( stderr, "[turn %ld] %s a=%ld b=%ld (t+%lu ms)\n",
                  (long) ++n, what, a, b, (unsigned long) nowMs_() );
    std::fflush( stderr );
}

// ---------------------------------------------------------------------------
// A one-line-per-second profile of this thread while an answer is arriving.
//
// The complaint that needed it was "cpu utilization climbs to 90% as the response
// finishes", and the instrument in place at the time said nothing at all -- no slow
// tick had been logged.  That was the lesson: handlers are not judged one at a time.
// A pump that takes 60 ms is not slow by any threshold worth writing, and twenty of
// them a second is more than the whole machine.  So this adds up the milliseconds
// spent in each second and prints the sum, which is a share of the processor rather
// than a list of spikes: the number out of 1000 is the percentage.
//
// `pumpsec` is everything the timer handler did, and `drive` the part of that which
// stepped the turn (the HTTP read, the model's bytes, the queue).  `layoutsec` is
// re-wrapping and drawing the transcript, and how many times that was.  What is left
// over is the wait for events and the driver's flush -- and the tick count says when
// to look there, because at the nominal twenty ticks a second, eleven ticks in a
// second means something outside this handler is holding the loop.
//
// A second with nothing in it says nothing: the lines appear when a second has spent
// at least 20 ms in the handler, so an idle session stays silent and an answering one
// speaks twenty times in each of its seconds.
struct UiProfile
{
    unsigned long sinceMs;
    long pumpMs, driveMs, layoutMs, layouts, ticks;
};

static UiProfile g_prof_ = { 0, 0, 0, 0, 0, 0 };

#if defined( __OS2__ )
// The VIO driver counts the calls that cost the box: every frame ends in some
// number of VioWrtCellStr's, and the scroll shortcut replaces runs of them with
// one VioScrollUp (hardwvos2.cpp).  Totals; the second below keeps the deltas.
extern "C" {
unsigned long tvVioStatCalls();
unsigned long tvVioStatScrolls();
unsigned long tvVioStatFlushMs();
}
#endif

// Called by the transcript view with what one layout of it cost.
static void noteUiLayout_( long ms )
{
    g_prof_.layoutMs += ms;
    ++g_prof_.layouts;
}

static void noteUiPump_( unsigned long tPump0, long driveMs )
{
    const unsigned long now = nowMs_();
    ++g_prof_.ticks;
    g_prof_.pumpMs  += (long) ( now - tPump0 );
    g_prof_.driveMs += driveMs;
    if( g_prof_.sinceMs == 0 )
    {
        g_prof_.sinceMs = tPump0;
        return;
    }
    if( now - g_prof_.sinceMs < 1000 )
        return;
    if( g_prof_.pumpMs >= 20 )
    {
        turnDebug_( "pumpsec", g_prof_.pumpMs, g_prof_.driveMs );
        turnDebug_( "layoutsec", g_prof_.layoutMs, g_prof_.layouts );
        turnDebug_( "ticksec", g_prof_.ticks, 0 );
#if defined( __OS2__ )
        // What the display asked for this second: cell-write calls made, and
        // scrolls that replaced runs of them.  The number that reads "the box
        // is drawing too much" lives here even when pumpsec says the
        // application is not -- local2.trc made that visible as kernel time
        // with the app itself asleep.
        {
            static unsigned long lastCalls = 0, lastScrolls = 0;
            const unsigned long c = tvVioStatCalls();
            const unsigned long s = tvVioStatScrolls();
            turnDebug_( "vio", (long) ( c - lastCalls ), (long) ( s - lastScrolls ) );
            lastCalls = c;
            lastScrolls = s;
        }
#endif
    }
    g_prof_.sinceMs = now;
    g_prof_.pumpMs = g_prof_.driveMs = g_prof_.layoutMs = 0;
    g_prof_.layouts = g_prof_.ticks = 0;
}

// A clock that quits the program, so that leaving atui can be scripted.
//
// OS/2 has no SIGTERM to catch and Alt-X needs a keyboard wired to the machine, so
// before this the only way to exit atui on the target was a person sitting in front of
// it -- which is exactly why its shutdown path (worker joined, terminal restored,
// statics destroyed in some order) had never been run there.  `--ask` made the first
// half of a session scriptable; this makes the second half scriptable, and the pair is
// what lets the whole life of the program be tested from the other side of the world.
//
// It quits through the same endModal Alt-X uses, nothing more.  0 means not armed.
unsigned long quitAfterMs_()
{
    static const char *value = std::getenv( "ATUI_QUIT_AFTER_MS" );
    if( value == 0 || *value == '\0' || *value == '0' )
        return 0;
    unsigned long ms = 0;
    for( const char *p = value; *p >= '0' && *p <= '9'; ++p )
        ms = ms * 10 + (unsigned long) ( *p - '0' );
    return ms;
}

// --- text helpers -------------------------------------------------------------

// Wrapping lives in tui/wrap.{h,cpp}, shared with the reasoning renderer; this
// keeps the transcript's and the approval box's callsites short.
static std::vector<std::string> wrapText_( const std::string &s, int width )
{
    return atui::tui::wrapText( s, width );
}

// Module helpers (outer namespace; definitions appear after TApp).
TStatusLine *initStatusLine_( TRect r );
TMenuBar *initMenuBar_( TRect r );
TDeskTop *initDeskTop_( TRect r );
void appendUser_( const char *text );
void appendReply_( const char *text );
void processMessage_();
void focusInput_();
void relayoutPanels_();
void pumpChat_();
void retireTurnThread_();
TMenu *buildSwitchModelMenu_();
void refreshSwitchModelMenu_();
TMenu *buildSessionsMenu_();
void refreshSessionsMenu_();

// What a sessions verb did, and the words for it on the transcript.
// The enum sits up here because the menu-bar dispatch (TApp below)
// answers a session pick with it, and C++98 cannot forward-declare
// one.  The helpers that print an op need the transcript's complete
// type and are defined where it lives.
enum SessionOp { soOK = 0, soBusy = 1, soNoRow = 2, soNoTitle = 3,
                 soFull = 4 };

bool sessionsBusy_();
SessionOp sessionSwitch_( std::size_t i );
void applySessionOp_( SessionOp op );

// Something about the sessions changed: the menu-listed world hears
// about it from here (see refreshSessionsMenu_ and, on the windowed
// front, the driver's menu sync).
void sessionsChanged_();
void updateProviderStatus_();
void updatePermissionStatus_();
void showProvidersDialog_();
void pickSwitchModel_( int index );
void showSwitchModelDialog_();
void showUndoDialog_();
void maybeRecoverInterruptedWrites_();
ushort execDialog_( TView *d );

// Put the whole screen back: every view draws again and the driver sends every
// cell whether or not it thinks it changed.
//
// A driver that sends only what has changed cannot notice that the screen *lost*
// something, so what is lost stays lost.  That is the report from the box: after a
// security prompt went up and came down, in a session larger than 80x25, the menu
// bar was gone and the bottom rows were wrong.  Nothing here can see why -- a row
// the screen lost while the shadow believed it was already right, or the session
// redrawing itself behind us -- and nothing the driver does afterwards would fix
// it, because afterwards it only sends changes.  So the two moments a box covers
// the desktop are the two moments the screen is put back: draw the desktop, the
// menu bar and the status line again, and tell the driver to send them.
//
// One screenful of cells per call -- 2 KB of cells at 80x25, more at the box's
// size -- at the two moments a dialog a person answers by hand covers the desktop.
// (Also the moment an external text editor is done with the terminal: Options >
// Prompts asks for exactly this after $EDITOR closes.)
void repaintScreen_()
{
    if( TProgram::deskTop )    TProgram::deskTop->redraw();
    if( TProgram::menuBar )    TProgram::menuBar->drawView();
    if( TProgram::statusLine ) TProgram::statusLine->drawView();
    THardwareInfo::redrawScreen();
}

#ifdef ATUI_HAVE_NETWORK
// --- tool approval (the turn asks, this thread answers) ----------------------
//
// A tool the policy could not clear is put to the user: the turn calls
// onApprovalNeeded from inside step(), the sink parks the question here, and the
// next pump shows the modal box and calls answerApproval().  Nothing blocks and
// nothing is handed between threads, so the only rule is that the dialog is shown
// outside step() -- see pumpChat_.
//
// No question and no answer means no: a turn that is cancelled while a question is
// open simply never runs the tool, which is the safe direction for the mistake.


// What the user made of a confirmation request. The third answer is not "allow
// this kind of thing": it is this call, tool and arguments included, for the
// rest of the run - the same key the plan cache uses, so a build loop that runs
// `make test` forty times asks once and not forty times.
enum ApprovalAnswer { apNo = 0, apOnce = 1, apSession = 2 };

// The approval box, with one reflex of its own: if a stop was asked for -- terminal
// closed, `kill`, Ctrl-C -- close the dialog with cmNo on the next event.
//
// It has to be here rather than on the tick, because the tick is the code that is
// sitting inside this dialog: `pumpChat_()` opens it from the timer handler and blocks in
// `execView`, and a second tick cannot walk back into the pump (`g_inStep_` says no) --
// so while the box is up, nothing else in atui is going to look at the flag.  What does
// arrive is tvision's own traffic to the modal group: measured with an instrumented
// dialog, broadcasts of `evBroadcast` come through within a few hundred milliseconds of
// the box opening, which is what makes the check fire without anybody touching a key.
//
// cmNo because "the program is ending" is not a yes: nothing that had not already been
// cleared before the dialog opened is run on the way out.  And the flag stays set -- the
// tick that runs after this dialog returns finds it and quits through the path that
// cancels a turn and waits for the worker.
//
// Measured against a real endpoint, asked to run `touch /tmp/atui_stop_probe` (outside
// the project, so it asks) and sent a SIGTERM with the box on screen:
//
//     with this class    stopped in 0.3s, status 0, the file never created   (x4)
//     without it         still waiting at 8s, needed SIGKILL; file never created
class ApprovalDialog : public TDialog
{
public:
    ApprovalDialog( const TRect &bounds, TStringView title )
        : TWindowInit( &TDialog::initFrame ),
          TDialog( bounds, title )
    {
    }

    virtual void handleEvent( TEvent &event )
    {
        if( event.what != evNothing && atui::core::shutdownRequested() )
        {
            clearEvent( event );
            endModal( cmNo );
            return;
        }
        TDialog::handleEvent( event );
    }
};

// Show the confirmation dialog for a pending tool approval. Modal: it runs a
// nested event loop on this thread.
//
// Not stock messageBox() - that sizes itself for about three lines of text and
// silently clips the rest, which here would hide the one line saying what is
// actually about to run. This box is laid out around the message instead, and
// No is the default button, so Enter and Esc both decline.
int showApprovalDialog_( const atui::tools::ApprovalRef &req )
{
    // The keys are spelled out because the box is safe by default: Enter and
    // Esc decline, so approving has to be a deliberate keystroke.
    //
    // Wide enough to show a command, narrow enough to keep the frame on screen.
    const short deskW = TProgram::deskTop ? TProgram::deskTop->size.x : 80;
    const short deskH = TProgram::deskTop ? TProgram::deskTop->size.y : 25;
    short textW = 64;
    if( textW > deskW - 12 ) textW = (short) ( deskW - 12 );
    if( textW < 24 )         textW = 24;

    // The box is laid out in three parts and wrapped in three parts, because one
    // part of it cannot be allowed to lose its last rows. This used to be one
    // string wrapped once and cut at the bottom, and the measurement of that on
    // a 24-row terminal with a long command was a box of script whose closing
    // question had been cut off: an "Allow this to run?" that is not on the
    // screen is not a question.
    std::vector<std::string> head = wrapText_(
        "The model wants to run the \"" + req->tool + "\" tool.", textW );

    // The command, at two columns less and hung under the frame: a line long
    // enough to wrap continues under the command rather than at the margin,
    // which is the difference between one command over three rows and three
    // things that all look like they are about to run. (The transcript's record
    // does the same; see the kTool branch of relayout().)
    std::vector<std::string> cmd = wrapText_( req->summary, textW - 2 );
    for( size_t i = 0; i < cmd.size(); ++i )
        cmd[i] = "  " + cmd[i];

    // Why it is asking in the first place: the same sentence the transcript
    // records and the log writes, so "what rule put this in front of me" gets
    // answered where the decision is made.
    std::vector<std::string> tail;
    if( !req->reason.empty() )
    {
        tail.push_back( std::string() );
        std::vector<std::string> why =
            wrapText_( "Why it is asking: " + req->reason, textW );
        tail.insert( tail.end(), why.begin(), why.end() );
    }
    tail.push_back( std::string() );
    std::vector<std::string> ask = wrapText_(
        "Allow this to run?\n"
        "(Alt-Y yes, Alt-R yes and remember this exact command, Enter no)", textW );
    tail.insert( tail.end(), ask.begin(), ask.end() );

    // Never taller than the desktop. The command gives up the rows: it is the
    // only part of the box that is commentary on something else, and what is
    // missing is said out loud with "...".
    short maxRows = (short) ( deskH - 8 );
    if( maxRows < 1 ) maxRows = 1;
    int cmdRoom = (int) maxRows - (int) head.size() - (int) tail.size() - 1;
    if( cmdRoom < 1 ) cmdRoom = 1;
    if( (int) cmd.size() > cmdRoom )
    {
        cmd.resize( (size_t) cmdRoom );
        cmd.back() += "...";
    }

    std::vector<std::string> rows = head;
    rows.push_back( std::string() );
    rows.insert( rows.end(), cmd.begin(), cmd.end() );
    rows.insert( rows.end(), tail.begin(), tail.end() );
    // The same clip as always, for a terminal too short for the parts: the
    // closing question is worth more than the command, so this cuts the wrong
    // end and is only here so the box has a chance of fitting.
    if( (short) rows.size() > maxRows )
    {
        rows.resize( maxRows );
        rows.back() += "...";
    }

    std::string text;
    for( size_t i = 0; i < rows.size(); ++i )
    {
        if( i != 0 ) text += "\n";
        text += rows[i];
    }
    // Folded here, once, rather than at each of the pieces above: everything the dialog
    // shows comes off the network -- the tool's own words, the judge's reason, the
    // command the model wrote -- and this is the last point before it reaches a terminal
    // whose character set may be an 8-bit codepage.
    text = atui::tui::foldForTerminal( text );

    const short w = (short) ( textW + 6 );
    const short h = (short) ( (short) rows.size() + 5 );
    const std::string title = atui::tui::foldForTerminal( "Confirm - " + req->tool );
    ApprovalDialog *d = new ApprovalDialog( TRect( 0, 0, w, h ), title.c_str() );
    d->options |= ofCentered;
    d->insert( new TStaticText( TRect( 3, 1, (short) ( w - 2 ), (short) ( h - 4 ) ),
                                text.c_str() ) );
    // Buttons. TVision gives a dialog's initial focus to the view inserted
    // LAST, and a focused TButton becomes the default (TButton::setState calls
    // makeDefault on sfFocused) - so the declining button goes in last, and
    // Enter and Esc both decline while Alt-Y allows.
    //
    // The session button needs three button widths of room; on a terminal too
    // narrow for that the dialog degrades to yes/no rather than overlapping.
    const bool room = ( w >= 50 );
    short xSession = (short) ( w - 37 );
    short xYes     = room ? xSession : (short) ( w - 25 );
    d->insert( new TButton( TRect( xYes, (short) ( h - 3 ),
                                   (short) ( xYes + 10 ), (short) ( h - 1 ) ),
                            "~Y~es", cmYes, bfNormal ) );
    if( room )
    {
        d->insert( new TButton( TRect( (short) ( w - 26 ), (short) ( h - 3 ),
                                       (short) ( w - 15 ), (short) ( h - 1 ) ),
                                // Alt-S is the "Switch model" menu, so this
                                // button is "Remember", on a keystroke that is
                                // free. Its command has to be one of the four
                                // TDialog recognises as ending a dialog
                                // (cmOK/cmCancel/cmYes/cmNo) - anything else is
                                // swallowed and the button does nothing - and
                                // cmOK is the one this box does not otherwise
                                // use.
                                "~R~emember", cmOK, bfNormal ) );
    }
    d->insert( new TButton( TRect( (short) ( w - 14 ), (short) ( h - 3 ),
                                   (short) ( w - 4 ), (short) ( h - 1 ) ),
                            "~N~o", cmNo, bfDefault ) );

    // Going up: put the screen back, so the box is drawn over a desktop the
    // application knows is on the screen.
    repaintScreen_();
    // And the box's own size next to the screen's in the debug log: the report says
    // a session larger than 80x25 lays this prompt out wrongly, and the box's own
    // console is the only place that knows what its session is.
    turnDebug_( "dlgscreen", (long) THardwareInfo::getScreenRows(),
                (long) THardwareInfo::getScreenCols() );
    turnDebug_( "dlgdesk", (long) deskW, (long) deskH );
    turnDebug_( "dlgbox", (long) w, (long) h );

    // The desktop, not the application group: this is what every other dialog in
    // atui does, and it is what makes the box clickable - a view executed on
    // TProgram::application gets keyboard but its mouse hit-testing is off by the
    // desktop's own frame, so clicks land nowhere.
    const ushort r = execDialog_( d );
    TObject::destroy( d );
    // Coming down: redrawing what was under the box is tvision's job and it does
    // it -- into the driver's shadow, where anything matching what the shadow
    // already holds is never sent.  A row the screen had lost is exactly such a
    // row, which is how a corrupted prompt stays corrupted.
    repaintScreen_();
    if( r == cmYes ) return apOnce;
    if( r == cmOK )  return apSession;
    return apNo;
}

#endif // ATUI_HAVE_NETWORK

// Every modal tvision dialog in the program runs through here, and for
// the windowed front that is the one moment the keyboard changes hands.
// The entry field owns it on the main screen; while a dialog drawn in
// the page is running, its keys belong to the page window -- PM sends
// WM_CHAR to the focus window, and a dialog whose window does not have
// the focus is a picture of a dialog.  The driver counts, so a dialog
// that opens a dialog leaves the keys parked on the page until the last
// one closes, and returns them to the entry field exactly once.
// Native PM dialogs never appear here: WinDlgBox runs its own modal loop
// with its own focus, and the driver counts those through pmNoteDialog.
ushort execDialog_( TView *d )
{
    const bool guard = THardwareInfo::windowed()
                       && gPmDialogs != 0 && gPmDialogs->keysToPage != 0;
    if( guard )
        gPmDialogs->keysToPage( 1 );
    // The desktop, not the application group: every dialog here is run
    // on the desktop so its mouse hit-testing lands (see the note in
    // showApprovalDialog_), falling back to the application only when
    // there is no desktop yet.
    const ushort answer = TProgram::deskTop
        ? TProgram::deskTop->execView( d )
        : TProgram::application->execView( d );
    if( guard )
        gPmDialogs->keysToPage( 0 );
    return answer;
}

// The chat transcript. Replaces the plain TTerminal so we can render the
// model's answers as styled markdown (headings, emphasis, syntax-highlighted
// code blocks, lists, tables...), show the reasoning/"thinking" stream as
// collapsible blocks, keep a lasting record of every tool call ("$ command"
// plus its result, collapsible when the output is long), and toggle a block
// with a mouse click or Ctrl-T. Derives from TScroller for free scrollbar +
// scrolling. Rendering is span-based: each row is a vector of Spans whose Role
// mapColor() turns into a color.
class TranscriptView : public TScroller
{
public:
    TranscriptView( const TRect& bounds, TScrollBar *vBar ) noexcept :
        TScroller( bounds, 0, vBar )
    {
        options &= ~ofSelectable;   // never focusable: typing stays in the input
        eventMask |= (evMouseDown | evMouseWheel);
        expandAll_ = false;
        follow_ = true;
        firstDirty_ = 0;
        batchDepth_ = 0;
        layoutDirty_ = false;
        restartLayout_ = false;
        streamWait_ = false;
        forceLayout_ = false;
        lastLayoutMs_ = 0;
        lastLayoutCostMs_ = 0;
        ans_.valid = false;
        ans_.block = 0;
        ans_.width = -1;
        ans_.settled = 0;
        ans_.scan.init();
    }

    // --- document building (called on the UI thread) ---------------------

    // A tick drains up to 64 records at once. Between these two calls the appends
    // accumulate and the batch's end lays out and repaints once, rather than sixty
    // times. It is the other half of the fix for the 5 second tick handler measured on
    // the box: incremental layout makes a rebuild cheap, batching makes it happen once.
    void beginBatch() { ++batchDepth_; }
    void endBatch()
    {
        if( batchDepth_ > 0 )
            --batchDepth_;
        if( batchDepth_ != 0 || !layoutDirty_ )
            return;
        // The same interval as changed_(), and this is the path that matters: the
        // pump drains a tick's records inside a batch, so the layout a streaming
        // answer pays for happens here, once a tick.
        if( streamMayWait_() )
        {
            streamWait_ = true;
            return;
        }
        relayout();
    }

    void appendUser( const std::string &text )
    {
        closeOpen();
        Block b; b.kind = kUser; b.text = text; b.open = false; b.expanded = false;
        blocks_.push_back( b );
        follow_ = true;
        changed_( blocks_.size() - 1 );
    }

    void appendStatus( const std::string &text )
    {
        closeOpen();
        Block b; b.kind = kStatus; b.text = text; b.open = false; b.expanded = false;
        blocks_.push_back( b );
        changed_( blocks_.size() - 1 );
    }

    // A tool call is being made: start a record of it. Unlike a status line this
    // stays in the transcript, so what was run - and what it did - remains
    // visible afterwards. The record stays open until its result arrives, which
    // is what makes a slow command visible while it runs.
    void appendTool( const std::string &preview )
    {
        closeOpen();
        Block b;
        b.kind = kTool; b.text = preview; b.open = true; b.expanded = false;
        blocks_.push_back( b );
        changed_( blocks_.size() - 1 );
    }

    // Who let the open tool record through, and why. Kept separate from the
    // command line because the two arrive at different moments: the call is
    // announced, then decided, then run - and the record should say which rule
    // answered, or a permission system is indistinguishable from a lucky guess.
    void appendToolNote( const std::string &note )
    {
        if( blocks_.empty() || blocks_.back().kind != kTool ||
            !blocks_.back().open )
            return;
        blocks_.back().note = note;
        changed_( blocks_.size() - 1 );
    }

    // The outcome of the tool call whose record is still open. A result that
    // arrives with no open record (e.g. after a failed turn) becomes its own.
    void appendToolResult( const std::string &result )
    {
        if( blocks_.empty() || blocks_.back().kind != kTool ||
            !blocks_.back().open )
            appendTool( "(tool result)" );
        blocks_.back().out = result;
        closeOpen();
        changed_( blocks_.size() - 1 );
    }

    void appendThinking( const std::string &chunk )
    {
        if( blocks_.empty() || blocks_.back().kind != kThinking ||
            !blocks_.back().open )
        {
            closeOpen();
            Block b; b.kind = kThinking; b.open = true;
            b.expanded = expandAll_;
            blocks_.push_back( b );
        }
        blocks_.back().text += chunk;
        changed_( blocks_.size() - 1 );
    }

    void appendAnswer( const std::string &chunk )
    {
        if( blocks_.empty() || blocks_.back().kind != kAnswer ||
            !blocks_.back().open )
        {
            closeOpen();
            Block b; b.kind = kAnswer; b.open = true; b.expanded = false;
            blocks_.push_back( b );
        }
        blocks_.back().text += chunk;
        changed_( blocks_.size() - 1 );
    }

    void finishReply()
    {
        closeOpen();
        changedNow_( blocks_.empty() ? 0 : blocks_.size() - 1 );
    }

    // --- session switching ------------------------------------------------

    // The document as it stands, for the session that owns it.
    void storeInto( std::vector<Block> &out ) const { out = blocks_; }

    // Swap the whole document for another session's.  None of the old
    // one's layout survives: the rows and the row ends are rebuilt from
    // scratch, and the streaming answer's cache belongs to a block that
    // is not on this screen.  `follow_` returns: a session you switch
    // to is read from its last word, not from wherever you were reading
    // the one you left.
    void restoreFrom( const std::vector<Block> &blocks )
    {
        blocks_ = blocks;
        restartLayout_ = true;
        ans_.valid = false;
        core::clearAll( ans_.rows );
        follow_ = true;
        changedNow_( 0 );
    }

    // The application's timer.  What makes the throttling below honest: the text
    // that arrived during the interval is laid out on the first tick after it, so a
    // stream is never left waiting for a chunk that has already been drawn
    // somewhere else.
    void onTick()
    {
        if( !streamWait_ || batchDepth_ > 0 || blocks_.empty() )
            return;
        if( unsigned( nowMs_() - lastLayoutMs_ ) < streamIntervalMs_() )
            return;
        relayout();
    }

    // Toggle every thinking block (Ctrl-T).
    void toggleThinkingAll()
    {
        expandAll_ = !expandAll_;
        size_t first = blocks_.size();
        for( size_t i = 0; i < blocks_.size(); ++i )
            if( blocks_[i].kind == kThinking )
            {
                blocks_[i].expanded = expandAll_;
                if( i < first ) first = i;
            }
        changedNow_( first );
    }

    // Reflect a persisted default without flipping it (called once at startup).
    void setThinkingExpandAll( bool expand )
    {
        expandAll_ = expand;
        for( size_t i = 0; i < blocks_.size(); ++i )
            if( blocks_[i].kind == kThinking )
                blocks_[i].expanded = expandAll_;
    }

    // --- TView / TScroller overrides -------------------------------------

    virtual void draw()
    {
        if( layoutDirty_ )
            relayout();   // painted while a batch is open: relayout does not repaint one
        int top = delta.y;
        for( int row = 0; row < size.y; ++row )
        {
            int li = top + row;
            // Fill the whole row with its background role first. Code rows use
            // rCode so the code background spans edge-to-edge (and blank lines
            // inside a fence still read as code) rather than only under text.
            unsigned char bgRole = ( li >= 0 && li < (int) lines_.size() )
                                       ? lines_[li].bg : rNormal;
            writeChar( 0, row, ' ', bgRole, (ushort) size.x );
            if( li < 0 || li >= (int) lines_.size() ) continue;
            int x = 0;
            const std::vector<Span> &spans = lines_[li].spans;
            for( size_t s = 0; s < spans.size() && x < size.x; ++s )
            {
                if( !spans[s].text.empty() )
                    writeStr( (short) x, (short) row,
                              spans[s].text.c_str(), spans[s].role );
                x += atui::core::displayWidth( spans[s].text );
            }
        }
    }

    virtual void handleEvent( TEvent &event )
    {
        if( event.what == evMouseWheel )
        {
            // A notch moves as many lines as the user set (Options >
            // Scrolling); one line reads as stalled next to how fast a wheel
            // turns.
            const int step = atui::settings::wheelLines();
            int d = ( event.mouse.wheel & mwDown ) ? step
                  : ( ( event.mouse.wheel & mwUp ) ? -step : 0 );
            if( d != 0 )
            {
                int maxTop = (int) lines_.size() - size.y;
                if( maxTop < 0 ) maxTop = 0;
                int nt = delta.y + d;
                if( nt < 0 ) nt = 0;
                if( nt > maxTop ) nt = maxTop;
                follow_ = ( nt >= maxTop );
                scrollTopTo( nt );
                clearEvent( event );
                return;
            }
        }
        else if( event.what == evMouseDown &&
                 ( event.mouse.buttons & mbLeftButton ) )
        {
            int row = event.mouse.where.y - origin.y;
            int li = delta.y + row;
            if( li >= 0 && li < (int) lines_.size() && lines_[li].toggle )
            {
                int b = lines_[li].block;
                if( b >= 0 && b < (int) blocks_.size() &&
                    ( blocks_[b].kind == kThinking ||
                      blocks_[b].kind == kTool ) )
                {
                    blocks_[b].expanded = !blocks_[b].expanded;
                    changedNow_( (size_t) b );   // a click answers now, not in 120ms
                    clearEvent( event );
                    return;
                }
            }
        }
        TScroller::handleEvent( event );
    }

    // PgUp / PgDn, one page at a time: the wheel's arithmetic with a
    // page for a notch, because these keys reach the transcript through
    // TApp's interception rather than its own event path -- the prompt
    // holds the focus and the classic focus chain lets one view hear a
    // key.  Follow keeps its meaning: paging back to the last line
    // resumes following the stream, paging up stops it.
    void pageBy( int pages )
    {
        const int step = size.y > 2 ? size.y - 2 : 1;
        int maxTop = (int) lines_.size() - size.y;
        if( maxTop < 0 ) maxTop = 0;
        int nt = delta.y + pages * step;
        if( nt < 0 ) nt = 0;
        if( nt > maxTop ) nt = maxTop;
        follow_ = ( nt >= maxTop );
        scrollTopTo( nt );
    }

    // Move the top line to `nt`.  TScroller's own scrollTo is a pure
    // scrollbar conversation -- it sets the bar's value and lets
    // scrollDraw read it back into delta -- so with no bar (the windowed
    // front, where the scrollbar is the driver's native one) it silently
    // does nothing, and every scroll that ran through it died: the
    // follow of the stream, the page keys, the wheel, even the thumb's
    // direct jump.  With no bar there is nothing to converse with:
    // delta.y is the whole of the scroller's position, so move it and
    // repaint.  The bar's path is untouched, character for character.
    void scrollTopTo( int nt )
    {
        if( vScrollBar != 0 )
            scrollTo( 0, nt );
        else if( nt != delta.y )
        {
            delta.y = nt;
            drawView();
        }
    }

    // The PM front's native scrollbar (hardwspm.cpp) asks these two:
    // how far this view scrolls and where it sits, and where to put the
    // first line when the thumb says so. Follow keeps its meaning in
    // both directions: the thumb at the end is the stream's end, and
    // the thumb anywhere else is a reader who wants to stay put.
    void scrollExtent( int &total, int &view, int &pos )
    {
        total = (int) lines_.size();
        view  = size.y > 0 ? size.y : 1;
        pos   = delta.y;
    }
    void scrollToLine( int line )
    {
        int maxTop = (int) lines_.size() - size.y;
        if( maxTop < 0 ) maxTop = 0;
        if( line < 0 ) line = 0;
        if( line > maxTop ) line = maxTop;
        follow_ = ( line >= maxTop );
        scrollTopTo( line );
    }

    // The scrollbar moved the view (click or drag on the bar). Keep the
    // "follow the bottom" flag in step with it: jumping up stays up, and
    // returning the thumb to the end resumes following the stream. Without
    // this, only the wheel kept follow_ correct and a bar-clicked-away view
    // still yanked back to the bottom on the next repaint.
    //
    // With no bar there is no value to read, and the base implementation
    // reads the missing bar as zero -- which pins the view to its top on
    // every call, and TScroller::changeBounds calls this from every
    // resize: the prompt growing was enough to strand a reading mid-
    // transcript. With no bar, delta is the truth: clamp it to what the
    // content allows, keep follow honest, repaint.
    virtual void scrollDraw()
    {
        if( vScrollBar != 0 )
        {
            TScroller::scrollDraw();
            int maxTop = (int) lines_.size() - size.y;
            if( maxTop < 0 ) maxTop = 0;
            follow_ = ( delta.y >= maxTop );
            return;
        }
        int maxTop = (int) lines_.size() - size.y;
        if( maxTop < 0 ) maxTop = 0;
        if( delta.y > maxTop )
            delta.y = maxTop;
        follow_ = ( delta.y >= maxTop );
        drawView();
    }

    // Re-clamp the scroll position after the view was resized (e.g. the prompt
    // grew and this view lost rows) and repaint.
    void reflow()
    {
        int maxTop = (int) lines_.size() - size.y;
        if( maxTop < 0 ) maxTop = 0;
        if( follow_ || delta.y > maxTop )
            delta.y = maxTop;
        setLimit( 0, (int) lines_.size() );
        drawView();
    }

    virtual void changeBounds( const TRect &bounds )
    {
        TScroller::changeBounds( bounds );
        // Every wrap depends on the width, so nothing laid out at the old size can be
        // kept -- which is exactly what restartLayout_ is for.
        restartLayout_ = true;
        relayout();
    }

    virtual void setState( ushort aState, Boolean enable )
    {
        TScroller::setState( aState, enable );
        if( vScrollBar )
            vScrollBar->show();
    }

    virtual TColorAttr mapColor( uchar index )
    {
        // Roles are the styling vocabulary (see md_style.h); what a role looks
        // like is the theme's business (see theme.h).
        return roleAttr( Role( index ) );
    }

private:
    // Kind and Block are in tui/sessions.h: the session store carries
    // the very records this view renders, and two owners of that type
    // would be two chances for them to disagree.
    struct RLine {
        std::vector<Span> spans; int block; bool toggle;
        unsigned char bg;                    // whole-row background role
        RLine() : spans(), block( -1 ), toggle( false ), bg( rNormal ) {}
        RLine( const std::vector<Span> &s, int b, bool g,
               unsigned char bgRole = rNormal )
            : spans( s ), block( b ), toggle( g ), bg( bgRole ) {}
    };

    // A single-span row (used for user / status / thinking text).
    static RLine plainLine( const std::string &t, unsigned char role,
                            int b, bool g )
    {
        RLine r; r.spans.push_back( Span( t, role ) );
        r.block = b; r.toggle = g; return r;
    }

    // Settled-prefix cache for the answer block that is being streamed: the
    // rows of the bytes that can no longer change, and the scanner that finds
    // where that is (see SettleScan in tui/markdown.h, and the kAnswer path in
    // relayout()). One block streams at a time, so one slot is enough; it
    // belongs to the block `block`, was made at `width`, and covers the first
    // `settled` bytes of that block's text.
    struct AnswerCache {
        bool               valid;
        size_t             block;
        int                width;
        size_t             settled;   // bytes of bl.text covered by rows
        std::vector<RLine> rows;      // those rows, already rendered
        atui::tui::SettleScan scan;
    };
    AnswerCache ans_;

    // Maximum height of a collapsed tool record (command, result and hint
    // together). Anything longer starts collapsed and is expanded by a click.
    enum { kToolRows = 5 };

    // Drop blank rows at both ends (tool output usually ends in a newline and
    // the model-facing result starts with one after the exit code).
    static void trimBlankRows_( std::vector<std::string> &v )
    {
        size_t a = 0, b = v.size();
        while( a < b && v[a].find_first_not_of( " \t" ) == std::string::npos ) ++a;
        while( b > a && v[b - 1].find_first_not_of( " \t" ) == std::string::npos )
            --b;
        v.erase( v.begin() + b, v.end() );
        v.erase( v.begin(), v.begin() + a );
    }

    // The body of an expanded thinking block. Everything about how reasoning
    // looks - plain prose, code blocks like an answer's, three-column indent -
    // lives in tui/thinking.cpp, where it can be tested without a terminal.
    void emitThinking_( const std::string &text, int b, int width )
    {
        std::vector<Line> body = atui::tui::renderThinkingBody( text, width );
        for( size_t i = 0; i < body.size(); ++i )
            lines_.push_back( RLine( body[i].spans, b, true, body[i].bg ) );
    }

    void closeOpen()
    {
        for( size_t i = 0; i < blocks_.size(); ++i )
        {
            if( !blocks_[i].open )
                continue;
            blocks_[i].open = false;
            // An open block renders differently from a closed one -- a tool record
            // says what is still running -- so closing one dirties it.
            if( i < firstDirty_ ) firstDirty_ = i;
        }
    }

    void relayout()
    {
        const unsigned long t0 = nowMs_();
        layoutDirty_ = false;
        streamWait_ = false;
        forceLayout_ = false;
        lastLayoutMs_ = t0;
        const int width = size.x > 0 ? size.x : 1;

        // Where the rebuild starts. `lines_` is the wrapped form of `blocks_`, and
        // almost every change is at the end of it: a streamed chunk extends the last
        // block, a result completes one, a new record adds one. For those the rows up to
        // the changed block are kept and only that block's own rows -- and anything after
        // it -- are re-wrapped. `restartLayout_` says nothing can be kept, which is what
        // a resize does.
        //
        // Before this, every chunk of every answer re-wrapped the whole transcript and
        // repainted the whole view. On the box, a 250-line streamed answer spent 5.05
        // seconds in one tick handler, and the keyboard was dead for as long as the model
        // kept talking (TESTING.md, "The transcript was the freeze").
        size_t first = firstDirty_;
        // Rows of the streaming answer's settled prefix that can stay exactly
        // where they are instead of being rebuilt (see the kAnswer path and
        // SettleScan); only the first dirty block can keep rows.
        size_t keepRows = 0;
        if( restartLayout_ || first == 0 || first > rowsEnd_.size() )
        {
            first = 0;
            core::clearAll( lines_ );
            core::clearAll( rowsEnd_ );
        }
        else
        {
            // `rowsEnd_[i]` covers blocks 0..i, so keeping blocks 0..first-1 means
            // keeping `first` entries -- and truncating the rows to where entry
            // `first-1` ended. Getting this by one keeps the old copy of the changed
            // block's rows while appending the new one, which is a transcript that
            // repeats the answer: caught by counting copies of the answer's tail on
            // screen before and after this change (2 before the fix below, 1 after).
            size_t keep = rowsEnd_[ first - 1 ];
            // What SettleScan called settled does not change when the answer
            // grows, so its rows -- and the spacer in front of them -- can
            // survive the rebuild. Copying them back from the cache every
            // pump instead would cost what settling just saved.
            if( !ans_.rows.empty() && ans_.valid && ans_.block == first &&
                ans_.width == width && first < blocks_.size() &&
                blocks_[first].kind == kAnswer &&
                blocks_[first].text.size() >= ans_.settled &&
                lines_.size() >= keep + 1 + ans_.rows.size() )
            {
                keep += 1 + ans_.rows.size();
                keepRows = ans_.rows.size();
            }
            lines_.resize( keep );
            rowsEnd_.resize( first );
        }
        restartLayout_ = false;

        for( size_t b = first; b < blocks_.size(); ++b )
        {
            if( !lines_.empty() && !( b == first && keepRows > 0 ) )
                lines_.push_back( RLine() );   // blank spacer between blocks
            const Block &bl = blocks_[b];
            // What the terminal is shown, which for an 8-bit console is not what
            // arrived. Folded here, at the last point before the screen, rather than on
            // the way in, because a streamed answer arrives in chunks and a multi-byte
            // character can be split between two of them -- by now the block holds the
            // whole text. Blocks keep what was sent so a copy, an export or a fold
            // toggle sees the original. An answer folds per region instead (below),
            // which is the same bytes but a paragraph at a time.
            const std::string text =
                ( bl.kind == kAnswer )
                    ? std::string()
                    : atui::tui::foldForTerminal( bl.text );
            const std::string out  = atui::tui::foldForTerminal( bl.out );
            const std::string note = atui::tui::foldForTerminal( bl.note );
            if( bl.kind == kUser )
            {
                std::vector<std::string> w =
                    wrapText_( "> " + text, width );
                for( size_t i = 0; i < w.size(); ++i )
                    lines_.push_back( plainLine( w[i], rUser, (int) b, false ) );
            }
            else if( bl.kind == kStatus )
            {
                std::vector<std::string> w = wrapText_( text, width );
                for( size_t i = 0; i < w.size(); ++i )
                    lines_.push_back( plainLine( w[i], rStatus, (int) b, false ) );
            }
            else if( bl.kind == kTool )
            {
                // "$ the command" (continuation lines indented under it), then
                // what it returned. Collapsed, a record is kept to kToolRows
                // rows in total so one chatty command cannot push the
                // conversation off screen: the command first - it *is* the
                // record, so it is never cut - then as much of the result as
                // fits, then the hint that expands it.
                int outW = ( width > 12 ) ? width - 2 : width;
                std::vector<std::string> rl = wrapText_( out, outW );
                trimBlankRows_( rl );

                // The marker and the indent go on the rows *after* wrapping, not
                // into the text before it: "$ " and "\n  " folded into the string
                // wrap only indents the lines the command itself broke, so a
                // command line longer than the terminal came back to the margin
                // on its second row and read as two records.
                std::vector<std::string> cl = wrapText_( text, outW );
                for( size_t i = 0; i < cl.size(); ++i )
                    cl[i] = std::string( i == 0 ? "$ " : "  " ) + cl[i];

                // The permission note, on its own rows, marked like a comment so
                // it cannot be mistaken for the command or for its output. Four
                // columns, hung the same way: "# ..." then blanks under it.
                std::vector<std::string> nl;
                if( !note.empty() )
                {
                    int noteW = ( width > 12 ) ? width - 4 : width;
                    nl = wrapText_( note, noteW );
                    for( size_t i = 0; i < nl.size(); ++i )
                        nl[i] = std::string( i == 0 ? "  # " : "    " ) + nl[i];
                }

                bool   foldable = cl.size() + nl.size() + rl.size()
                                  > (size_t) kToolRows;
                size_t shown = rl.size();
                if( foldable && !bl.expanded )
                {
                    // -1: the hint. The command and its note are never cut: they
                    // are what was decided, the result is commentary.
                    int room = kToolRows - (int) cl.size() - (int) nl.size() - 1;
                    shown = ( room > 0 ) ? (size_t) room : 0;
                    if( shown > rl.size() ) shown = rl.size();
                }

                for( size_t i = 0; i < cl.size(); ++i )
                    lines_.push_back( plainLine( cl[i], rTool, (int) b,
                                                 foldable ) );
                for( size_t i = 0; i < nl.size(); ++i )
                    lines_.push_back( plainLine( nl[i], rToolOut, (int) b,
                                                 foldable ) );
                for( size_t i = 0; i < shown; ++i )
                    lines_.push_back( plainLine( "  " + rl[i], rToolOut,
                                                 (int) b, foldable ) );
                if( foldable )
                {
                    // The std::string roundabout in the first arm: the two arms
                    // of a conditional have to be one type, and Borland 5.02
                    // stops at "Two operands must evaluate to the same type"
                    // instead of building the string the way the standard says.
                    std::string hint = bl.expanded
                        ? std::string( "  (click to collapse)" )
                        : "  .. " + atui::core::toString(
                              (unsigned long) (rl.size() - shown) )
                          + " more lines (click to expand)";
                    lines_.push_back( plainLine( hint, rHead, (int) b, true ) );
                }
            }
            else if( bl.kind == kAnswer )
            {
                // Markdown: headings, emphasis, lists, tables and syntax
                // highlighted code blocks become styled spans.
                //
                // render() costs the length of what it is given, and while an
                // answer streams the pump asks for it again and again -- at
                // its worst once per chunk, which is an answer costing its
                // length times its duration. The text is append-only and
                // SettleScan knows which prefix of it is final, so that prefix
                // is rendered once into ans_.rows and every pump after it
                // re-renders only the unsettled tail: the current paragraph,
                // not the answer. The rows already in lines_ that came from
                // the cache stay in place (keepRows above), so settling costs
                // what it settles and nothing more.
                size_t rowsIn = ( b == first ) ? keepRows : 0;
                if( !( ans_.valid && ans_.block == b && ans_.width == width
                       && bl.text.size() >= ans_.settled ) )
                {
                    ans_.valid   = true;
                    ans_.block   = b;
                    ans_.width   = width;
                    ans_.settled = 0;
                    core::clearAll( ans_.rows );
                    ans_.scan.init();
                }
                size_t bound = ans_.scan.feed( bl.text );
                if( ans_.scan.dead )
                {
                    // A link definition can change text above it, so no
                    // prefix of this answer is final and the cache is off:
                    // render the whole answer, as before settling existed.
                    ans_.settled = 0;
                    core::clearAll( ans_.rows );
                    std::vector<Line> md = atui::tui::render(
                        atui::tui::foldForTerminal( bl.text ), width );
                    for( size_t i = 0; i < md.size(); ++i )
                        lines_.push_back(
                            RLine( md[i].spans, (int) b, false, md[i].bg ) );
                }
                else
                {
                    // A closed block settles to the end: nothing arrives
                    // below it any more.
                    if( !bl.open && bl.text.size() > bound )
                        bound = bl.text.size();
                    if( bound > ans_.settled )
                    {
                        std::string seg = atui::tui::foldForTerminal(
                            bl.text.substr( ans_.settled, bound - ans_.settled ) );
                        std::vector<Line> segLines =
                            atui::tui::render( seg, width );
                        for( size_t i = 0; i < segLines.size(); ++i )
                            ans_.rows.push_back( RLine( segLines[i].spans,
                                                         (int) b, false,
                                                         segLines[i].bg ) );
                        ans_.settled = bound;
                    }
                    for( size_t i = rowsIn; i < ans_.rows.size(); ++i )
                        lines_.push_back( ans_.rows[i] );
                    if( bl.text.size() > ans_.settled )
                    {
                        std::string tail = atui::tui::foldForTerminal(
                            bl.text.substr( ans_.settled ) );
                        std::vector<Line> md = atui::tui::render( tail, width );
                        for( size_t i = 0; i < md.size(); ++i )
                            lines_.push_back(
                                RLine( md[i].spans, (int) b, false, md[i].bg ) );
                    }
                }
            }
            else // kThinking
            {
                std::string head = bl.expanded ? "[-] thinking ("
                                               : "[+] thinking (";
                head += atui::core::toString( (unsigned long) bl.text.size() );
                head += bl.expanded ? " chars)  click/Ctrl-T to collapse"
                                    : " chars)  click/Ctrl-T to expand";
                std::vector<std::string> hw = wrapText_( head, width );
                for( size_t i = 0; i < hw.size(); ++i )
                    lines_.push_back( plainLine( hw[i], rHead, (int) b, true ) );
                if( bl.expanded )
                    emitThinking_( text, (int) b, width );
            }
            rowsEnd_.push_back( lines_.size() );
        }

        firstDirty_ = blocks_.size();

        int contentH = (int) lines_.size();
        setLimit( 0, contentH );
        int maxTop = contentH - size.y;
        if( maxTop < 0 ) maxTop = 0;
        if( follow_ || delta.y > maxTop )
            scrollTopTo( maxTop );
        // While a batch is open the caller is still appending; it repaints once at the
        // end of the batch instead of once per record.
        if( batchDepth_ == 0 )
            drawView();

        // What that cost, in the same log as the ticks.  It is the number the
        // interval below is built from, and without it the box's "90% cpu" is a
        // complaint and not a measurement: 147 rows of transcript turned out to be
        // about 120 ms of layout there, which is why eight layouts a second --
        // enough for a fast reader on a machine with cores to spare -- is all of
        // this machine.
        lastLayoutCostMs_ = nowMs_() - t0;
        turnDebug_( "layout", (long) lastLayoutCostMs_, (long) lines_.size() );
        noteUiLayout_( (long) lastLayoutCostMs_ );
    }

    // The earliest block whose rows in `lines_` are no longer current, and the row each
    // block ends at -- which is what lets a rebuild start in the middle. Blocks are only
    // added at the end and never removed or reordered, so a block index stays meaningful
    // for the life of the transcript.
    //
    // One layout of a block costs the length of that block: it is folded, rendered and
    // re-wrapped whole.  While an answer is streaming, the block that changed used to be
    // the whole answer so far, and the pump calls in 20 times a second, so the cost of
    // an answer was its length multiplied by its duration -- which is the report from
    // the box: "high cpu utilization occurs as the size of the response grows".
    // Measured on a modern host at 13 ns a byte per layout (0.8 ms for a 32 kB answer,
    // and a whole answer streamed that way costs 263 ms of CPU it does not need); the
    // box is a good deal slower per byte, and it has nothing else to spend on.  The
    // settled-prefix cache in the kAnswer path is what ended that: while an answer
    // streams, a layout now costs its newest paragraph, not its length (SettleScan in
    // tui/markdown.h, and the local-screen profile in TESTING.md that asked for it).
    //
    // A block that is still being written is nevertheless re-laid out at most every
    // kStreamIntervalMs.  Nothing is dropped: the text keeps accumulating in the block,
    // and onTick() lays out whatever arrived once the interval has passed.  The last
    // word -- closing the block, a tool's result, a click -- is never deferred, because
    // that is the state a person reads.
    void changed_( size_t fromBlock )
    {
        if( fromBlock < firstDirty_ )
            firstDirty_ = fromBlock;
        if( batchDepth_ > 0 )
        {
            layoutDirty_ = true;
            return;
        }
        if( streamMayWait_() )
        {
            streamWait_ = true;
            return;
        }
        relayout();
    }

    // Whether a layout can wait for the next tick: the only thing dirty is the block
    // that is still being written, and the screen was laid out for it less than the
    // interval ago.  Anything else -- a block that has just closed, a record of a
    // different kind, a resize, a click that expanded something -- is a state a
    // person reads, and is laid out when it happens.
    bool streamMayWait_() const
    {
        return !forceLayout_ && !restartLayout_
            && firstDirty_ + 1 == blocks_.size()
            && !blocks_.empty() && blocks_.back().open
            && unsigned( nowMs_() - lastLayoutMs_ ) < streamIntervalMs_();
    }

    // How long to hold off the next layout of a block that is still arriving.
    //
    // A layout costs the document's unsettled tail plus a full pass over the
    // visible rows, so a fixed interval is the wrong promise to make: 120 ms is
    // eight repaints a second of a short answer, which is fine, and eight
    // repaints a second of a long one on a machine that pays per row, which on
    // the box once measured 90% of the machine doing nothing but re-rendering
    // rows that mostly did not change.  Four times the last layout's cost
    // spends at most a quarter of the cpu on repainting whatever the document's
    // size, and the floor and ceiling keep it sane at both ends: never busier
    // than eight a second, never slower than one a second, which is a screen
    // that is still visibly alive while an answer pours.
    unsigned long streamIntervalMs_() const
    {
        unsigned long cost = lastLayoutCostMs_;
#if defined( __OS2__ )
        // The display is the other half of a frame and, on the box, the more
        // expensive half: what the last flush cost the session -- the scroll
        // calls and cell writes it made, timed inside the driver -- counts
        // against the same quarter of the machine the layout does.  A P4 pays
        // a few milliseconds and the floor stands; a 486 pays tens and the
        // interval takes notice by itself, without a table of machine speeds.
        cost += tvVioStatFlushMs();
#endif
        unsigned long want = kStreamIntervalMs;
        if( 4 * cost > want )
            want = 4 * cost;
        if( want > kStreamIntervalMaxMs )
            want = kStreamIntervalMaxMs;
        return want;
    }

    // A change whose result is the state a person reads: lay it out now.  The flag
    // is not cleared here -- a forced change that arrives inside a batch (the end of
    // an answer does exactly that) has to survive until the batch's layout, and
    // relayout() is the thing that takes it back off.
    void changedNow_( size_t fromBlock )
    {
        forceLayout_ = true;
        changed_( fromBlock );
    }

    // How often a block that is still streaming may be re-laid out.  Eight times a
    // second is more text than an eye can read; the layouts it saves are the ones
    // that cost the most, because they are the longest.
    enum { kStreamIntervalMs = 120, kStreamIntervalMaxMs = 1000 };

    std::vector<Block> blocks_;
    std::vector<RLine> lines_;
    std::vector<size_t> rowsEnd_;
    size_t firstDirty_;
    int    batchDepth_;
    bool   layoutDirty_;
    bool   restartLayout_;
    // A layout that was put off because a block was still streaming, and the clock
    // reading of the last one that ran (see changed_() and onTick()).
    bool   streamWait_;
    bool   forceLayout_;
    unsigned long lastLayoutMs_;
    // The cost of the last layout, in milliseconds: the only other thing the
    // document's size is allowed to be measured by.
    unsigned long lastLayoutCostMs_;
    bool expandAll_;
    bool follow_;
};

/* The PM front's native scrollbar seam: hardwspm.cpp owns the bar and
   knows nothing of transcripts, this file owns the transcript and knows
   nothing of bars -- these two functions are the whole conversation,
   pulled by the driver's event pump. The console builds never reference
   them, and a definition nothing calls costs nothing. */
extern "C" void pmTranscriptExtent( int *total, int *view, int *pos )
{
    *total = 0;
    *view  = 1;
    *pos   = 0;
    if( g_transcript_ != 0 )
        g_transcript_->scrollExtent( *total, *view, *pos );
}

extern "C" void pmTranscriptJump( int line )
{
    if( g_transcript_ != 0 )
        g_transcript_->scrollToLine( line );
}


// --- PromptInput: a wrapping, auto-growing prompt ----------------------------
//
// The classic TInputLine cannot wrap: it keeps one screen column per character
// and its draw() just repaints that single row. So we implement the prompt our-
// selves. It stores a byte buffer (the transcript layout model throughout this
// app is "1 byte == 1 column") and soft-wraps it into rows of `width` columns,
// wrapping on spaces where possible. The panel grows and shrinks to fit those
// rows; when the text is longer than the panel allows (see relayoutPanels_) it
// scrolls vertically and keeps the caret visible.
//
// Row 0 of the view is a horizontal separator drawn between the transcript
// above and the text below.
class PromptInput : public TView
{
public:
    PromptInput( const TRect &bounds ) noexcept
        : TView( bounds ), cursor_( 0 ), top_( 0 )
    {
        options |= ofSelectable;
        eventMask |= evMouseDown;
        // TView does NOT ask for a text caret - its state is just sfVisible, and
        // TView::resetCursor() (computeCaretSize) only places the terminal caret
        // when sfVisible|sfCursorVis|sfFocused are all set. Widgets that take
        // text set the flag themselves (see TInputLine), so a custom editor has
        // to call showCursor() or setCursor() silently does nothing.
        showCursor();
    }

    // The buffer contents (bytes).
    const std::string &text() const { return buf_; }
    void setText( const std::string &t )
    {
        buf_ = t;
        if( cursor_ > buf_.size() ) cursor_ = buf_.size();
    }
    void clear() { core::clearAll( buf_ ); cursor_ = 0; top_ = 0; }

    // Number of wrapped rows the current text needs at the given width.
    int rowCount( int w )
    {
        rewrap( w );
        return (int) rows_.size();
    }

    // Byte width available for text (the view's full width).
    int columnWidth() const { return size.x > 0 ? size.x : 1; }

    virtual void draw()
    {
        // Row 0 is the separator, rows 1.. are the text.  Neither is blanked first:
        // every row this view owns is written exactly once, in the pass that gives it
        // its final content (see the loop below for why that is the whole cost of a
        // frame).
        if( size.y >= 1 )
            writeChar( 0, 0, '-', (uchar) rInputSep, (ushort) size.x );

        rewrap( columnWidth() );

        // Keep the caret on a visible wrapped row (row 0 is the separator).
        int visRows = size.y - 1;
        if( visRows < 1 ) visRows = 1;
        int cr = 0, cc = 0;
        caretPos( cr, cc );
        // A row that is exactly as wide as the view leaves no cell at column
        // size.x, and a caret outside the view is dropped instead of drawn.
        if( cc > size.x - 1 ) cc = size.x - 1;
        // Don't allow scrolling past the last wrapped row (e.g. right after the
        // panel grew and top_ was left over from a shorter height).
        int maxTop = (int) rows_.size() - visRows;
        if( maxTop < 0 ) maxTop = 0;
        if( top_ > cr ) top_ = cr;
        if( cr >= top_ + visRows ) top_ = cr - visRows + 1;
        if( top_ > maxTop ) top_ = maxTop;
        if( top_ < 0 ) top_ = 0;

        // One write per row, padded to the full width.  The padding is what makes a
        // single write safe: `text + spaces` covers whatever the previous frame left
        // there, so a shorter buffer or a narrower panel erases itself instead of needing
        // a blanking pass first.  Writing each cell at most once per draw is also what
        // makes a frame cost what changed: the old shape of this function blanked every
        // row and then wrote the text over the blank, and a terminal driver cannot tell
        // "spaces then text" from a change, so both halves went out -- 685 bytes a second
        // at an idle prompt with the separator already fixed, and 6.2 KB a second before
        // any of this.
        for( int r = 0; r < visRows; ++r )
        {
            const int idx = top_ + r;
            std::string line = ( idx >= 0 && idx < (int) rows_.size() )
                                 ? rows_[idx] : std::string();
            // Clip and pad in columns.  The padding is what makes the write safe -- it has
            // to cover whatever the previous frame drew here -- so a pad counted in bytes
            // leaves the tail of the old frame showing whenever the text holds a
            // multi-byte character, and a clip taken at a byte cuts that character in
            // half.  rewrap() already keeps rows within the width; this is the same width.
            line = atui::core::clipToColumns( line, size.x );
            const int used = atui::core::displayWidth( line );
            if( used < size.x )
                line.append( (size_t) (size.x - used), ' ' );
            writeStr( 0, (short)(r + 1), line.c_str(), (uchar) rInput );
        }

        if( (state & sfFocused) && cr >= top_ && cr < top_ + visRows )
            setCursor( cc, (short)(cr - top_ + 1) );
        else
            // Park the caret outside the view instead of calling hideCursor():
            // that clears sfCursorVis permanently (only TInputLine ever puts it
            // back), so the caret would never return after the first refocus.
            setCursor( -1, -1 );
    }

    virtual void handleEvent( TEvent &event )
    {
        if( event.what == evMouseDown )
        {
            focus();
            // A click inside a text box means "type here", so it moves the
            // caret.  Taking the focus without moving the caret is invisible
            // work whenever the caret was somewhere else, which is the normal
            // case: clicking into the middle of a wrapped message to fix a
            // word left the caret at the end and the fix went to the bottom of
            // the message (measured -- a click at column 11 of a 38-column line
            // put the next character at column 40).
            placeCaretAt( event.mouse.where );
            relayoutPanels_();
            clearEvent( event );
            return;
        }
        if( event.what != evKeyDown ) { TView::handleEvent( event ); return; }

        ushort c = event.keyDown.keyCode;
        int w = columnWidth();
        bool handled = true;

        // Navigation / editing keys (keyCode is reliable for these on every
        // platform).
        switch( c )
        {
            case kbLeft:  if( cursor_ > 0 ) cursor_ = prevChar( cursor_ ); break;
            case kbRight: if( cursor_ < buf_.size() ) cursor_ = nextChar( cursor_ ); break;
            case kbHome:  cursor_ = 0; break;
            case kbEnd:   cursor_ = buf_.size(); break;
            case kbBack:
                if( cursor_ > 0 ) { size_t p = prevChar( cursor_ ); core::eraseAt( buf_, p, cursor_ - p ); cursor_ = p; }
                break;
            case kbDel:
                if( cursor_ < buf_.size() ) { core::eraseAt( buf_, cursor_, nextChar( cursor_ ) - cursor_ ); }
                break;
            case kbUp:    moveVert( -1, w ); break;
            case kbDown:  moveVert(  1, w ); break;
            default:
            {
                // Printable text. Read it from the UTF-8 text buffer rather than
                // keyCode: many terminals (and bracketed paste) deliver the
                // character only in `text` with keyCode == 0. Control bytes are
                // skipped so Enter/Esc/accelerators still bubble up to TApp.
                if( event.keyDown.controlKeyState & (kbCtrlShift | kbAltShift) )
                {
                    handled = false;    // leave Ctrl/Alt combos to the app/menu
                    break;
                }
                TStringView txt = event.keyDown.getText();
                bool inserted = false;
                for( int i = 0; i < (int) event.keyDown.textLength; ++i )
                {
                    unsigned char b = (unsigned char) txt[i];
                    if( b < 32 ) continue;                 // control (incl. Enter)
                    buf_.insert( cursor_, 1, (char) b );
                    ++cursor_;
                    inserted = true;
                }
                handled = inserted;
                break;
            }
        }

        if( handled )
        {
            relayoutPanels_();
            clearEvent( event );
        }
        else
            TView::handleEvent( event );
    }

protected:
    // Caret position as (wrapped row, column) using the current rows_.
    void caretPos( int &row, int &col )
    {
        row = 0; col = 0;
        for( int i = 0; i < (int) rows_.size(); ++i )
        {
            size_t start = rowStart( i );
            size_t end = start + rows_[i].size();
            if( cursor_ <= end )
            {
                row = i;
                // Columns, not the byte distance from the start of the row: with a byte
                // distance the caret sits one cell too far right for every continuation
                // byte before it, so typing an accented letter or an ideograph moves the
                // caret away from where the next character will go.
                col = ( cursor_ > start )
                    ? atui::core::displayWidth( buf_.substr( start, cursor_ - start ) )
                    : 0;
                if( col < 0 ) col = 0;
                return;
            }
            row = i;                        // fallback: last row
        }
        if( !rows_.empty() )
        {
            size_t start = rowStart( rows_.size() - 1 );
            col = ( cursor_ > start )
                ? atui::core::displayWidth( buf_.substr( start, cursor_ - start ) )
                : 0;
            if( col < 0 ) col = 0;
        }
    }

    // Byte offset of the position `col` columns into wrapped row `i`.  The inverse of
    // caretPos(), needed whenever a column (kept from a previous row by an up/down move)
    // has to become a position in the buffer again.
    size_t offsetAtColumn( int i, int col )
    {
        const size_t start = rowStart( i );
        if( i < 0 || i >= (int) rows_.size() )
            return start;
        const std::string &row = rows_[i];
        size_t p = 0;
        int used = 0;
        while( p < row.size() )
        {
            size_t bytes = 1;
            const int c = atui::core::charCells( row, p, &bytes );
            if( used + c > col )
                break;
            used += c;
            p += bytes;
        }
        return start + p;
    }

    // Moves the caret to a mouse click.  The wrapped row under the pointer,
    // however many columns into it the pointer was: `offsetAtColumn` is the
    // same walk caretPos() inverts, so a click lands on a character boundary
    // and a click on the right half of an ideograph lands in front of it,
    // which is where the character the user is pointing at begins.
    // Coordinates outside the text are clipped rather than refused: a click
    // below the last row of a two-line message means the end of that message,
    // and a click on the separator row above it means the same column of the
    // first row, since the separator is part of this view and the click landed
    // in the box either way.
    void placeCaretAt( const TPoint &where )
    {
        rewrap( columnWidth() );
        if( rows_.empty() ) { cursor_ = 0; return; }
        int visRows = size.y - 1;               // row 0 of the view is the separator
        if( visRows < 1 ) visRows = 1;
        const TPoint p = makeLocal( where );
        int row = top_ + p.y - 1;
        if( row < top_ ) row = top_;
        if( row > top_ + visRows - 1 ) row = top_ + visRows - 1;
        if( row > (int) rows_.size() - 1 ) row = (int) rows_.size() - 1;
        if( row < 0 ) row = 0;
        cursor_ = offsetAtColumn( row, p.x );
    }

    // Move the caret up/down one visual row, keeping the column where possible.
    void moveVert( int dir, int w )
    {
        rewrap( w );
        int row, col;
        caretPos( row, col );
        int target = row + dir;
        if( target < 0 ) { cursor_ = 0; return; }
        if( target >= (int) rows_.size() )
        {
            if( dir > 0 ) cursor_ = buf_.size();
            return;
        }
        // `col` is a column, so it becomes a buffer position the same way the caret was
        // measured: walking whole characters, not adding the number.
        cursor_ = offsetAtColumn( target, col );
    }

    // Byte offset where wrapped row i begins. This has to come from the table
    // rewrap() builds, not from summing the row lengths: a wrap that breaks on
    // a space drops that space from the row, so the lengths no longer add up to
    // the buffer offsets (each dropped space shifted the caret one column left
    // on every wrapped row below it).
    size_t rowStart( int i )
    {
        if( i >= 0 && i < (int) rowOfs_.size() )
            return rowOfs_[i];
        return buf_.size();
    }

    // UTF-8 aware caret stepping: treat continuation bytes (0x80..0xBF) as part
    // of the preceding code point so Backspace/Delete and arrow keys move by a
    // whole character.  The layout measures columns (core/cells.h), so an ideograph
    // steps one character here and two columns in caretPos(): both are the same
    // character counted once, which is what kept them in agreement only by accident
    // while the layout was counting bytes.
    size_t prevChar( size_t p )
    {
        if( p == 0 ) return 0;
        size_t q = p - 1;
        while( q > 0 && ((unsigned char) buf_[q] & 0xC0) == 0x80 ) --q;
        return q;
    }
    size_t nextChar( size_t p )
    {
        size_t n = buf_.size();
        if( p >= n ) return n;
        size_t q = p + 1;
        while( q < n && ((unsigned char) buf_[q] & 0xC0) == 0x80 ) ++q;
        return q;
    }

    // Greedy word-wrap of buf_ into rows_ (each row without the trailing space).
    // The buffer is small (a single prompt line), so we just rebuild every time
    // rather than cache — a width-keyed cache goes stale the moment buf_ changes
    // from anywhere other than this function.
    void rewrap( int w )
    {
        core::clearAll( rows_ );
        core::clearAll( rowOfs_ );
        if( w < 1 ) w = 1;
        if( buf_.empty() ) { rows_.push_back( std::string() ); rowOfs_.push_back( 0 ); return; }
        // The app's wrap, in columns, with the byte offset of every row kept so the caret
        // can be placed.  Measuring this in bytes both cut a character in half on a hard
        // wrap and put the caret away from the text it belongs to.
        atui::tui::wrapOneOffsets( buf_, w, rows_, rowOfs_ );
    }

    virtual TColorAttr mapColor( uchar index )
    {
        return roleAttr( Role( index ) );
    }

    std::string              buf_;
    size_t                   cursor_;
    int                      top_;         // first visible wrapped row
    std::vector<std::string> rows_;        // wrapped display rows
    std::vector<size_t>      rowOfs_;      // byte offset each wrapped row starts at
};



class TApp : public TApplication
{
public:
    TApp()
        : TProgInit( &TApp::initStatusLine,
                      &TApp::initMenuBar,
                      &TApp::initDeskTop )
    {
        g_stub_ = new atui::core::ChatModelStub();
#ifdef ATUI_DEBUG_KEYS
        g_keylog = std::ofstream( "/tmp/atui_keylog.txt" );
        if( !g_keylog ) g_keylog << "keylog open failed\n";
#endif
    }

    ~TApp()
    {
        delete g_stub_;
        g_stub_ = 0;
#ifdef ATUI_HAVE_NETWORK
        // A turn still in flight at exit: refuse whatever it is waiting on, so it
        // stops waiting, then wait for the stack to finish with it -- the task and the
        // turn it holds are both about to go away.  This can take as long as a tool
        // call takes, because a child process is not interruptible: the same truth
        // `ChatTurn::cancel()` documents, arriving at exit instead of at Escape.
        if( g_turnThread_.running() )
        {
            // Requests, both of them, rather than cancellations: `requestStop()` is
            // checked between passes, `declineUnanswered()` releases a worker parked on
            // a dialog.  A bare join here was tried first, and it meant that quitting
            // during a turn waited for the model's answer before the process would close
            // -- which is indistinguishable from a hang to whoever is typing.
            g_queue_.requestStop();
            g_queue_.declineUnanswered();
            g_turnThread_.join();
        }
        // The store owns the sessions and the sessions held their turns:
        // with the worker joined and ChatTurn's complete type in sight,
        // let go of every one.  The store itself never frees a turn
        // (tui/sessions.h keeps the type incomplete on purpose).
        for( size_t i = 0; i < g_sessions_.count(); ++i )
            delete g_sessions_.session( i ).releaseTurn();
        g_turn_ = 0;
#endif
    }

    virtual void handleEvent( TEvent& event )
    {
        // Ctrl-T: expand/collapse all thinking blocks. Intercept before the
        // focused input line can consume the control character. Match the
        // control byte (0x14); the keyCode is (scancode<<8 | 0x14).
        if( event.what == evKeyDown &&
            ( event.keyDown.keyCode & 0x00FF ) == ( kbCtrlT & 0x00FF ) )
        {
            if( g_transcript_ )
                g_transcript_->toggleThinkingAll();
            clearEvent( event );
            return;
        }

        // PgUp / PgDn page the transcript from anywhere on the main
        // screen: the prompt holds the focus, the focus chain lets one
        // view hear a key, and these two would die in the prompt on
        // every front without landing on the one view worth scrolling.
        // The focus holder is deskTop's selected child -- the
        // validView(current) the toolkit itself answers to the query;
        // group->last is the insertion ring's anchor, a different animal
        // entirely, and an equality with the panels' pointers there is
        // never true (measured: PgUp stayed dead in the prompt with the
        // driver delivering the key fine).
        // A dialog keeps its own PgUp -- its lists page with them, and
        // while a dialog is up it, not the prompt, is the selected
        // child.
        if( event.what == evKeyDown && g_transcript_ != 0 && deskTop != 0 )
        {
            // The windowed front has no focusable view at all -- the
            // transcript declines focus by design and the native entry
            // holds the real keyboard -- so the focus test below could
            // never pass there, and the page keys the driver forwards
            // for the transcript's sake (the MLE router's, the native
            // bar's injected pages) died at the gate.  On that front the
            // keys arrive by policy, not by accident: whoever sends them
            // means the transcript.
            TView *focus = THardwareInfo::windowed()
                             ? g_transcript_
                             : validView( deskTop->current );
            if( focus == g_transcript_ || focus == g_prompt_ ||
                focus == g_vBar_ )
            {
                if( TKey( event.keyDown ) == TKey( kbPgUp ) )
                {
                    g_transcript_->pageBy( -1 );
                    clearEvent( event );
                    return;
                }
                if( TKey( event.keyDown ) == TKey( kbPgDn ) )
                {
                    g_transcript_->pageBy( 1 );
                    clearEvent( event );
                    return;
                }
            }
        }

        // The windowed front (PM) builds no in-grid menu bar, and its status
        // line is the native band -- initStatusLine_ returns 0 there -- so
        // every binding those two own on the other fronts is owned here: the
        // PM menu's picks arrive as exactly these Alt chords (and a user
        // typing them on a real keyboard gets the same command; the chords
        // are free without a menu bar).  The comparison is TKey against TKey,
        // the one the status line makes too: it holds for the driver's
        // injection encoding of scan+Alt with no character, which is what
        // KbdCharIn delivers for Alt chords on VIO as well.  Alt-X belongs
        // here above all: it is how the closed window asks the application
        // to end, and with the status line absent it was bound to nothing --
        // every close waited out the driver's five-second watchdog and died
        // to the force timer (measured: the whole 5-6 seconds, every time).
        if( event.what == evKeyDown && THardwareInfo::windowed() )
        {
            static const struct { ushort key, cmd; } kAltCommands[] =
                {
                { kbAltU, CmdUndo        },
                { kbAltP, CmdProviders   },
                { kbAltI, CmdSettings    },
                { kbAltR, CmdPrompts     },
                { kbAltN, CmdSessions    },
                { kbAltT, CmdTheme       },
                { kbAltS, CmdSwitchModel },
                { kbAltH, CmdHelp        },
                { kbAltA, CmdHelp        },
                { kbAltX, cmQuit         },
                };
            for( unsigned i = 0;
                 i < sizeof( kAltCommands ) / sizeof( kAltCommands[ 0 ] ); ++i )
                if( TKey( event.keyDown ) == TKey( kAltCommands[ i ].key ) )
                    {
                    event.what = evCommand;
                    event.message.command = kAltCommands[ i ].cmd;
                    event.message.infoPtr = 0;
                    break;
                    }
        }

        TApplication::handleEvent( event );

#ifdef ATUI_DEBUG_KEYS
        g_keylog << "what=" << (int)event.what
                 << " command=" << (int)event.message.command
                 << " keyCode=" << (int)event.keyDown.keyCode
                 << " mods=" << (int)event.keyDown.controlKeyState
                 << " text=" << (event.keyDown.textLength ? std::string(event.keyDown.text, (size_t)event.keyDown.textLength) : std::string(""))
                 << "\n";
        g_keylog.flush();
#endif

        // Periodic: poll the AI token queue and keep the prompt/transcript
        // split in sync with the desktop (cheap no-op when nothing changed, so
        // it also self-heals after a terminal resize).
        if( event.what == evBroadcast && event.message.command == cmTimerExpired )
        {
            turnDebug_( "tick", 0, 0 );   // before anything can swallow it, so a
                                          // quiet pump can be told from a quiet timer

            // Asked to stop -- the terminal closed, `kill`, Ctrl-C.  Handled here, on
            // the tick, because that is as close to the signal as this program can
            // safely get: the handler that noticed it may set a flag and nothing else
            // (`core/signals.h`).  Quitting goes through the same endModal Alt-X uses,
            // so a turn in flight is cancelled and waited for, and the screen is put
            // back by the code that took it over instead of by a handler halfway
            // through a write to a terminal nobody is reading.  This runs with a
            // dialog open too, and `endModal` here ends the program from under it
            // (measured: an approval question on screen, SIGTERM, gone in 0.3s with
            // status 0 and the tool never run).
            if( atui::core::shutdownRequested() )
            {
                // Not cleared.  Nothing here is done with the request yet: leaving
                // runs the TApp destructor, which waits for a worker that may be
                // sitting in a tool's child process or a socket read, and those
                // checks are what makes the difference between leaving and waiting
                // for the command.  Clearing it here once cost 40s of waiting for a
                // `sleep 40` whose kill should have been immediate (measured: the
                // tick saw the flag, cleared it, and the worker polled a flag that
                // had already been forgiven).
                turnDebug_( "stop", 0, 0 );
                clearEvent( event );
                endModal( cmQuit );
                return;
            }

            // The scripted exit, if it was armed (see quitAfterMs_()).
            if( g_quitAfterMs_ )
            {
                if( g_firstTickMs_ == 0 ) g_firstTickMs_ = nowMs_();
                else if( nowMs_() - g_firstTickMs_ >= g_quitAfterMs_ )
                {
                    turnDebug_( "quittimer", (long) g_quitAfterMs_,
                                (long) ( nowMs_() - g_firstTickMs_ ) );
                    clearEvent( event );
                    endModal( cmQuit );
                    return;
                }
            }

            // First thing: if the last run died with a file half written, that is
            // more urgent than anything the model is about to say. Runs once.
            maybeRecoverInterruptedWrites_();
            pumpChat_();
            relayoutPanels_();
            clearEvent( event );
            return;
        }

        if( event.what == evCommand )
        {
            const ushort cmd = event.message.command;

            // "Switch model" entry: the command carries the index of the
            // provider whose configured model was picked.
            if( cmd >= CmdSwitchModelBase &&
                cmd < CmdSwitchModelBase + kMaxSwitchModels )
            {
                pickSwitchModel_( cmd - CmdSwitchModelBase );
                clearEvent( event );
                return;
            }

            // Sessions dropdown entry: the command carries the seat.
            // Same shape, same reason; the pick reuses the dialog's
            // own verb, guard and marker line included, so the two
            // doors cannot drift.
            if( cmd >= CmdSessionBase &&
                cmd < CmdSessionBase + (int) atui::tui::SessionStore::kMaxSessions )
            {
                applySessionOp_( sessionSwitch_(
                    (std::size_t) ( cmd - CmdSessionBase ) ) );
                clearEvent( event );
                return;
            }

            switch( cmd )
            {
                case CmdHelp:
                    showHelp();
                    clearEvent( event );
                    break;
                case CmdProviders:
                    showProviders();
                    clearEvent( event );
                    break;
                case CmdTheme:
                    showTheme();
                    clearEvent( event );
                    break;
                case CmdSettings:
                    showSettings();
                    clearEvent( event );
                    break;
                case CmdPrompts:
                    showPrompts();
                    clearEvent( event );
                    break;
                case CmdSessions:
                    showSessions();
                    clearEvent( event );
                    break;
                case CmdUndo:
                    showUndoDialog_();
                    clearEvent( event );
                    break;
                case CmdSwitchModel:
                    showSwitchModelDialog_();
                    clearEvent( event );
                    break;
                case cmQuit:
                    clearEvent( event );
                    endModal( cmQuit );
                    break;
                default:
                    break;
            }
        }

        // Intercept Enter in the prompt and route it to the chat flow. Some
        // terminals report Enter as a key-down, others as a command event; the
        // PromptInput deliberately leaves Enter unconsumed so it reaches here.
        // Only act when the prompt itself has focus (not a modal dialog).
        bool enterPressed =
            ( event.what == evKeyDown && event.keyDown.keyCode == kbEnter ) ||
            ( event.what == evCommand  && event.message.command == kbEnter );
        if( g_prompt_ != 0 && enterPressed &&
            (g_prompt_->state & sfFocused) != 0 )
        {
            processMessage_();
            clearEvent( event );
            return;
        }
    }

private:
    static TStatusLine *initStatusLine( TRect r );
    static TMenuBar *initMenuBar( TRect r );
    static TDeskTop *initDeskTop( TRect r );
    void showHelp();
    void showProviders();
    void showTheme();
    void showSettings();
    void showPrompts();
    void showSessions();

    virtual TPalette& getPalette() const
    {
        if( TProgram::appPalette == apColor )
            return themePalette();
        return TApplication::getPalette();
    }
};

TStatusLine *TApp::initStatusLine( TRect r )
{
    return initStatusLine_( r );
}

TMenuBar *TApp::initMenuBar( TRect r )
{
    return initMenuBar_( r );
}

TDeskTop *TApp::initDeskTop( TRect r )
{
    return initDeskTop_( r );
}

// --- module-level implementations ------------------------------------------------

TStatusLine *initStatusLine_( TRect r )
{
    // The windowed front has a status line already -- a native PM button
    // along the bottom of the window, fed through the kit's status entry.
    // Drawing a second one inside the grid would be tvision's idea of a
    // status row on a screen that already owns the platform's, and every
    // row it takes is a row the transcript loses.  The two update calls
    // still run: on a windowed front they compose the same texts and hand
    // them to the native line, which needs them as badly as the items did.
    if( THardwareInfo::windowed() )
    {
        updateProviderStatus_();
        updatePermissionStatus_();
        return 0;
    }

    r.a.y = r.b.y - 1;
    // The first item is the active provider/model; its text is rewritten by
    // updateProviderStatus_() whenever a provider or model is switched. (It is
    // filled in right here: TVision builds the desktop before the status line,
    // so the app's start-up pass would be too early.)
    g_statusProvider_ = new TStatusItem( "  ", 0, 0 );
    // What atui is currently allowed to do without asking. A system that can
    // act on the user's behalf should say so while it is doing it, in one glance,
    // rather than explaining itself after the fact.
    g_statusPermission_ = new TStatusItem( "  ", 0, 0 );
    TStatusLine *line = new TStatusLine( r,
        *new TStatusDef( 0, 0xFFFF )
        + *g_statusProvider_
        + *g_statusPermission_
        + *new TStatusItem( "~Alt-H~  About", kbAltH, CmdHelp )
        + *new TStatusItem( " Ctrl-T  thinking", 0, 0 )
        + *new TStatusItem( "~Alt-X~  Quit",  kbAltX, cmQuit )
    );
    updateProviderStatus_();
    updatePermissionStatus_();
    return line;
}

TMenuBar *initMenuBar_( TRect r )
{
    // The windowed front (PM) says no: its menus are the desktop's, built
    // from the image's resources, and their picks arrive as the injected Alt
    // keys that the status line and the table in TApp::handleEvent bind.  A
    // second, in-grid menu bar would be tvision's idea of a menu on a screen
    // that already has the platform's.  The desktop keeps the row.
    if( THardwareInfo::windowed() )
        return 0;

    r.b.y = r.a.y + 1;
    // The "Switch model" dropdown must be a TSubMenu: in a menu-bar item chain,
    // "subMenu + menuItem" appends to the LAST top-level entry's own menu, so
    // only another TSubMenu creates a new top-level dropdown.
    g_switchModelMenu_ = new TSubMenu( "~S~witch model", kbAltS );
    delete g_switchModelMenu_->subMenu;    // the TSubMenu's empty menu
    g_switchModelMenu_->subMenu = buildSwitchModelMenu_();

    // Sessions have their own corner of the bar: Manage opens the
    // dialog, and below the divider every conversation is one click
    // away, the live one starred.  The windowed front builds its menu
    // from the image's resources (atuipm.rc's twin of this shape, the
    // driver filling the rows).
    g_sessionsMenu_ = new TSubMenu( "Sessio~n~s", kbAltN );
    delete g_sessionsMenu_->subMenu;
    g_sessionsMenu_->subMenu = buildSessionsMenu_();

    return new TMenuBar( r,
        *new TSubMenu( "~F~ile", kbAltF )
        + *new TMenuItem( "H~elp...",  CmdHelp, kbAltH, hcNoContext, "Alt-H" )
        // The journal's front door: every saved copy atui holds, and the two
        // things that can be done with one.
        + *new TMenuItem( "~Undo file...", CmdUndo, kbAltU, hcNoContext, "Alt-U" )
        + newLine()
        + *new TMenuItem( "~O~ptions", kbAltO,
              new TMenu(
                  *new TMenuItem( "~P~roviders...", CmdProviders, kbAltP,
                                  hcNoContext, "Alt-P" )
                  + *new TMenuItem( "Sett~i~ngs...", CmdSettings, kbAltI,
                                    hcNoContext, "Alt-I" )
                  + *new TMenuItem( "P~r~ompts...", CmdPrompts, kbAltR,
                                    hcNoContext, "Alt-R" )
                  + newLine()
                  + *new TMenuItem( "~T~heme...", CmdTheme, kbAltT,
                                    hcNoContext, "Alt-T" ) ) )
        + newLine()
        + *new TMenuItem( "E~xit...",  cmQuit,  kbAltX, hcNoContext, "Alt-X" )
        + newLine()
        + *g_sessionsMenu_
        + *g_switchModelMenu_
        + *new TSubMenu( "~A~bout", kbAltA )
        + *new TMenuItem( "ab~out...", CmdHelp, kbAltA, hcNoContext, "Alt-A" )
        + newLine()
    );
}

// The first row the panels may use.  Normally one below the desktop's top:
// the row the tvision menu bar is drawn across (the menu bar overlays the
// desktop, so leaving the row clear is the panels' job, not the desktop's).
// The windowed front builds no menu bar (initMenuBar_ returns 0), and the row
// goes back into service -- on a 25-row screen one row is four or five lines
// of transcript.
static int panelTop_( int desktopTop )
{
    return desktopTop + ( THardwareInfo::windowed() ? 0 : 1 );
}

TDeskTop *initDeskTop_( TRect r )
{
    // What the screen can show decides which colors the dark theme answers with,
    // so it is settled before anything is drawn. It cannot be settled any earlier
    // than this: tvision's hardware layer comes into being with the application
    // object (TAppInit creates it), and this is the first of the three init
    // handlers that object's construction calls.
    setDisplayColorMode( THardwareInfo::getScreenMode() );

    TDeskTop *d = new TDeskTop( r );

    int x1 = r.a.x;
    int y1 = r.a.y;
    int x2 = r.b.x;
    int y2 = r.b.y;

    // Save the desktop rect so the transcript + prompt can be re-laid-out
    // together as the prompt grows/shrinks (relayoutPanels_).
    g_dX1 = x1; g_dY1 = y1; g_dX2 = x2; g_dY2 = y2;

    // Initial placeholder geometry; relayoutPanels_() refines it below so both
    // panels share the desktop exactly (no gap, no overlap). The scrollbar is
    // exactly ONE column wide: TScrollBar decides its orientation from its width
    // (size.x == 1 means vertical), so a wider box is drawn - and clicked - as a
    // horizontal bar. Its own drawing already includes both end arrows.
    // The windowed front reserves neither the column nor the bottom row:
    // the native scrollbar stands outside the page and the native entry
    // field below it, so the desktop here is nothing but transcript. The
    // two views that wore those parts on a terminal are not created at
    // all -- which is the end of the "additional bar" too: what is never
    // drawn cannot ghost, and no hide-state can leak.
    const bool win = THardwareInfo::windowed();
    TRect sbRect( x2 - 1, panelTop_( y1 ), x2, y2 - 1 );
    TRect trRect( x1, panelTop_( y1 ), win ? x2 : x2 - 1,
                  win ? y2 : y2 - 1 );
    TRect inRect( x1, y2 - 2, x2, y2 - 1 );

    if( !win )
    {
        g_vBar_ = new TScrollBar( sbRect );
        g_vBar_->options &= ~ofSelectable;  // mouse-driven only; keep keyboard focus
                                            // on the prompt (see TranscriptView)
        d->insert( g_vBar_ );
    }

    // The scroller plumbing tolerates a null bar the way TScroller reads
    // it: every use of hScrollBar/vScrollBar in tscrolle.cpp tests first.
    g_transcript_ = new TranscriptView( trRect, g_vBar_ );
    g_transcript_->hideCursor();
    g_transcript_->setThinkingExpandAll( atui::settings::thinkingExpandAll() );
    d->insert( g_transcript_ );

    if( !win )
    {
        // Inserted last, but it is the only selectable view in the
        // desktop, so it receives the desktop's initial keyboard focus.
        g_prompt_ = new PromptInput( inRect );
        d->insert( g_prompt_ );
    }

    // Size the two panels to each other (prompt starts as separator + 1 row).
    relayoutPanels_();

    // The heartbeat, started in every configuration.  It arrived as "poll the token
    // queue", so it went inside the network block; everything the tick has grown since
    // -- noticing a stop request (SIGHUP, SIGTERM, Ctrl-C), the scripted exit,
    // recovering a file the last run left half written, keeping the two panels sized --
    // has nothing to do with having a server.  While it was gated, the no-transport
    // build ignored SIGTERM outright: nothing ever read the handler's flag, so the
    // program sat there until it was killed (measured: needed SIGKILL at 6s with the
    // timer inside the ifdef, stopped in 0.3s with it outside).  Fifty milliseconds of
    // a no-op pump is not a cost on any target this runs on.
    if( TProgram::application != 0 )
        TProgram::application->setTimer( 50, 50 );

#ifdef ATUI_HAVE_NETWORK
    // Periodic poll of the AI token queue (worker thread -> event loop).
    // And the permission agent: a second, cheap model that describes a command
    // the policy cannot settle by itself. It is only ever asked for a
    // description - tools/permissions.cpp decides - and with the mode set to
    // "agent" in a build that has no transport, nothing is installed here and
    // every undecided call is simply asked about.
    atui::tools::setPermissionJudge( &atui::net::oaiPermissionJudge() );
    updatePermissionStatus_();   // the label may now claim a model
#endif

    appendReply_( "atui (M2): type a message and press Enter." );
    updateProviderStatus_();   // status line shows "provider | model"
    focusInput_();
    return d;
}

// Lay out the transcript (top) and prompt (bottom) so they share the desktop
// exactly, with no gap and no overlap. The prompt is a separator row plus as
// many text rows as its current text needs (greedy-wrapped at the panel width),
// clamped so the transcript keeps at least a few rows. Call whenever the prompt
// text or the desktop size changes.
void relayoutPanels_()
{
    if( g_transcript_ == 0 ) return;

    // Sync with the real deskTop so a terminal resize is picked up the next
    // time we run (the periodic timer calls this even when idle).
    if( TProgram::deskTop )
    {
        const int ex = TProgram::deskTop->size.x, ey = TProgram::deskTop->size.y;
        if( ex != g_dX2 || ey != g_dY2 )
        {
            g_dX1 = 0; g_dY1 = 0; g_dX2 = ex; g_dY2 = ey;
        }
    }

    // The windowed front has nothing to split: the native entry field and
    // status line live outside the grid, the native bar outside the page,
    // and the desktop is transcript from edge to edge.  What is left of
    // "layout" is following the desktop to a new size -- which arrives
    // here through the heartbeat after TProgram::resizeScreen moved it --
    // and re-wrapping the transcript to the new width, the same call the
    // terminal front makes when its window changes.
    if( THardwareInfo::windowed() )
    {
        const TRect full( g_dX1, panelTop_( g_dY1 ), g_dX2, g_dY2 );
        if( !( g_transcript_->getBounds() == full ) )
        {
            g_transcript_->setBounds( full );
            g_transcript_->reflow();
        }
        return;
    }

    const int x1 = g_dX1, y1 = g_dY1, x2 = g_dX2, y2 = g_dY2;
    const int pwidth = x2 - 1 - x1;
    if( pwidth < 1 ) return;

    // How many text rows the prompt needs right now (separator excluded).
    int need = g_prompt_->rowCount( pwidth );
    if( need < 1 ) need = 1;

    const int bottom = y2 - 1;            // exclusive: last usable row is y2-2
    int avail = bottom - panelTop_( y1 ); // rows shared by transcript + prompt
    if( avail < 4 ) avail = 4;            // tiny terminal: give some room

    const int MIN_TR = 2;                 // keep some transcript visible
    int maxText = avail - 1 - MIN_TR;     // avail - separator - MIN_TR
    if( maxText < 1 ) maxText = 1;

    int textRows = need;
    if( textRows > maxText ) textRows = maxText;

    const int ptop = bottom - 1 - textRows;   // row 0 = separator, rows 1.. text

    const TRect pRect( x1, ptop, x2, bottom );
    const TRect tRect( x1, panelTop_( y1 ), x2 - 1, ptop );
    const TRect bRect( x2 - 1, panelTop_( y1 ), x2, ptop ); // one column, vertical

    const bool moved = !(g_prompt_->getBounds() == pRect);
    if( moved )
    {
        g_prompt_->setBounds( pRect );
        g_transcript_->setBounds( tRect );
        if( g_vBar_ )
        {
            g_vBar_->setBounds( bRect );
            // The explicit repaint below honours the native-scrollbar
            // hiding: this fork's drawView asks only about exposure,
            // and a view the windowed front decided is invisible must
            // stay unpainted, not merely unfocused.
            if( ( g_vBar_->state & sfVisible ) != 0 )
                g_vBar_->drawView();   // repaint reclaimed/vacated scrollbar columns
        }
    }

    // Always redraw the prompt (a few rows: cheap, and keeps the caret right), and
    // only touch the transcript when the split actually moved.
    //
    // "Cheap" was wrong on its own -- this runs from a 50 ms timer, so the panel is
    // repainted twenty times a second whether anything changed or not -- but the answer
    // is not to skip the redraw. Skipping was tried: a view in this framework cannot
    // know that nothing else has painted over it, and the result was an input line that
    // shows spaces because a sibling view had been drawn over the text (measured on the
    // target: the separator appeared and the typed characters never did). What has to
    // change is that a repaint must not *cost* anything when nothing changed, which is
    // what the driver's shadow is for (tvision/source/tvision/hardwvos2.cpp).
    if( moved ) g_transcript_->reflow();
    g_prompt_->drawView();
}

void focusInput_()
{
    if( g_prompt_ == 0 ) return;
    g_prompt_->clear();
    relayoutPanels_();
    g_prompt_->drawView();
    g_prompt_->focus();
}

void appendUser_( const char *text )
{
    String line;
    line += "> ";
    line += text;
    line += "\n\n";
    g_history_ += line.c_str();
    g_transcript_->appendUser( std::string( text ) );
}

void appendReply_( const char *text )
{
    String line;
    line += text;
    line += "\n\n";
    g_history_ += line.c_str();
    g_transcript_->appendAnswer( std::string( text ) );
    g_transcript_->finishReply();
}

#ifdef ATUI_HAVE_NETWORK
// Runs a turn until it is over, handing every record to the queue.
//
// This is the pump loop, and it lives here rather than in some generic runner because
// the decision it makes -- sleep, or step? -- belongs to whoever knows what the machine
// is waiting for.  `TurnQueue::waitIfWaiting()` is that knowledge expressed as data: the
// turn asked the user something, so sleeping is correct, and a thread burning a core
// beside an open dialog on a 30-year-old CPU would be the second worst thing it could
// do.  The worst would be spinning on the user's answer while the UI thread waits for a
// lock this one is holding.
//
// Nothing here touches the screen.  TVision belongs to the thread that created it, and
// that is not this one when there is a this one.
class TurnTask : public atui::core::Task
{
public:
    TurnTask() : turn_( 0 ), queue_( 0 ), armed_( false ) {}

    void set( atui::net::ChatTurn &turn, atui::net::TurnQueue &queue,
              const std::string &message )
    {
        turn_ = &turn;
        queue_ = &queue;
        message_ = message;
    }

    // The launch window: from the moment submit decides a thread will run this
    // task until the worker has the task in hand.  During it the thread exists
    // but the turn's own state has not left `tsIdle`, so `busy()` -- which means
    // "the state machine has something", and reads a member only the worker
    // writes -- answers no. A tick landing there used to read "turn over",
    // retire the thread with it, and `join()`: the UI waiting on a worker that
    // was about to ask the UI a question.  Measured on wine: the pump's last
    // line was `pretire`, forty-six milliseconds after the Enter, forever.
    //
    // `armed` closes that window with a fact the UI thread itself set before
    // creating the worker: there is a turn about to start. It is read only by
    // the joiner, and it is cleared by the worker's first instruction; a stale
    // "armed" can only delay a join by one tick, which is the safe direction.
    void arm()    { armed_ = true; }
    void disarm() { armed_ = false; }
    bool armed() const { return armed_; }

    virtual void run()
    {
        // Claim the turn in the state machine before anything else reads it:
        // the launch is what the UI thread must not mistake for an idle turn
        // (see ChatTurn::markLaunching), and `armed` only covers the span
        // before this stack existed -- the two overlap so that there is no
        // instruction between them that answers "not busy" to a live turn.
        turn_->markLaunching();
        armed_ = false;
        if( !turn_->start( message_, queue_ ) )
        {
            // Nothing was sent: say so, because the user already pressed Enter.
            // (Busy is not this: the caller refuses that before starting the thread.)
            queue_->onStatus( "the model was not asked (is a provider configured?)" );
            queue_->onTurnFinished( false );
            turn_->launchFailed();
            return;
        }
        // Run it to the end.  This is the whole reason for the thread: every wait in
        // here -- the DNS lookup, the first byte, a tool's child process -- is a wait
        // the screen does not have to sit through.
        while( turn_->busy() && !queue_->stopRequested() )
            driveOnce( kWorkerWaitMs );
    }

    // One pass of the pump: take any answer the UI left, then step or sleep.
    //
    // Split out so the build without threads can call it from the app timer instead of
    // running the loop above -- one body of logic either way, which is the entire point
    // of the arrangement, and the reason a `while` in `run()` cannot change behaviour
    // between the two platforms.
    void driveOnce( int waitMs )
    {
        bool allow = false, session = false;
        if( queue_->hasAnswer( allow, session ) )
        {
            turn_->answerApproval( allow, session );
            queue_->clearQuestion();
        }
        const bool waiting = queue_->waitIfWaiting();
        turnDebug_( "drive", turn_->busy() ? 1 : 0, waiting ? 1 : 0 );
        if( turn_->busy() && !waiting )
            turn_->step( waitMs );
        // Not `step( 50 )`, which is what this line used to say: the parameter arrived
        // here and was dropped on the floor, so the timer path -- the build with no
        // threads, where the comment above `drive()` explains at length why the wait
        // must be zero -- was waiting 50 ms inside select() on every tick, with a
        // keystroke queued behind it. Written as one body of logic for both callers,
        // ignored as one body of logic ignores it: a parameter that is not used is a
        // comment, and a comment that contradicts the code is worse than none.
    }

    // The timer's entry point, and the only one that checks the pointers: the turn may
    // not exist yet, and the timer runs from the first tick.
    //
    // Zero wait, and that number is not a detail: this is the build where this stack
    // pumps, so every millisecond spent inside `select` is a millisecond a keystroke
    // waits.  The worker has no such constraint, which is why it passes 50 -- a step
    // that waits is how you keep a thread from polling the network at full tilt.
    void drive()
    {
        if( turn_ == 0 || queue_ == 0 )
            return;
        driveOnce( 0 );
    }

    enum { kWorkerWaitMs = 50 };

private:
    atui::net::ChatTurn  *turn_;
    atui::net::TurnQueue *queue_;
    std::string           message_;
    bool                  armed_;
};

TurnTask g_task_;

// Where a record goes: the transcript, and only ever from the thread that owns it.
void showRecord_( const atui::net::TurnQueue::Record &rec )
{
    if( g_transcript_ == 0 )
        return;
    switch( rec.kind )
    {
        case atui::net::TurnQueue::tkText:
            g_transcript_->appendAnswer( rec.text );          break;
        case atui::net::TurnQueue::tkThinking:
            g_transcript_->appendThinking( rec.text );        break;
        case atui::net::TurnQueue::tkStatus:
            g_transcript_->appendStatus( rec.text );          break;
        case atui::net::TurnQueue::tkTool:
            g_transcript_->appendTool( rec.text );            break;
        case atui::net::TurnQueue::tkToolNote:
            g_transcript_->appendToolNote( rec.text );        break;
        case atui::net::TurnQueue::tkToolResult:
            g_transcript_->appendToolResult( rec.text );      break;
        case atui::net::TurnQueue::tkFinished:
            g_transcript_->finishReply();                     break;
    }
}

#endif // ATUI_HAVE_NETWORK

// Take back the thread of a turn that is over.
//
// `Thread` reports itself running from start() until join() -- that is the whole of
// its reporting, and the join is what makes the task safe to destroy -- and until
// now the only join in the program was the one in the destructor.  So the first
// answer of a session was also the last: every prompt after it was refused with
// "(busy, try again)" by a program whose model call had finished some time before.
// Found on the box's own screen, where a second question goes unanswered is a
// broken program rather than a failing test.
//
// Only a turn that is genuinely over is retired, and `busy()` is what says so:
// joining a running turn would leave `running()` false with the worker still
// stepping it, and the pump below would then step the same turn from this stack
// too.  Two stacks on one HTTP stream is a much worse bug than the one here.
//
// The wait is short by construction.  The worker posts its last record before
// returning, so what is left to wait for is a stack unwinding rather than the
// model -- and if that is ever not true, it is worth the tick pausing on it,
// because the alternative is a turn nobody owns.
void retireTurnThread_()
{
#ifdef ATUI_HAVE_NETWORK
    if( !g_turnThread_.running() )
        return;
    // A launch in progress is not a finished turn, whatever `busy()` says
    // before the worker has written the state machine's first word.
    if( g_task_.armed() )
        return;
    if( g_turn_ != 0 && g_turn_->busy() )
        return;
    g_turnThread_.join();
#else
    // No threads and no turn in flight, so nothing to take back.  The body is empty
    // rather than the function absent, because the two call sites are inside their
    // own `ATUI_HAVE_NETWORK` and the declaration is not: an ifdef around each call
    // would be two places to forget.
#endif
}

void pumpChat_()
{
#ifdef ATUI_HAVE_NETWORK
    turnDebug_( "pump", ( g_turn_ != 0 && g_turn_->busy() ) ? 1 : 0,
                g_transcript_ == 0 ? -1 : ( g_inStep_ ? 1 : 0 ) );
    if( g_transcript_ == 0 || g_inStep_ ) return;

    g_inStep_ = true;
    const unsigned long tPump0 = nowMs_();

    // Who steps the turn depends on the build; nothing below this line can tell, and
    // that is the design: a record that came from a worker's stack and one that came
    // from this stack are drawn by the same four lines.
    long driveMs = 0;
    if( !g_turnThread_.running() )
    {
        // A few passes per tick rather than one that waits: an answer arrives in
        // pieces over seconds and the 50ms timer paces the redraw, so the pump takes
        // what is ready now and gives the keyboard back.  A long wait inside step()
        // would hold a keystroke for its length.
        const unsigned long tDrive = nowMs_();
        for( int i = 0; i < 4; ++i )
        {
            if( g_turn_ == 0 || !g_turn_->busy() )
                break;
            g_task_.drive();
        }
        driveMs = (long) ( nowMs_() - tDrive );
    }

    // Records, oldest first.  The cap is per tick so that a long answer spreads over
    // ticks instead of holding the screen still for the whole of it; the next tick
    // takes the rest, and nothing is lost because the queue keeps them.
    //
    // Timed, and the whole pump below timed too, because a measured gap between tick
    // lines means a tick handler that took that long -- the tick line is written first --
    // and on the box a long streamed answer produced 5 second gaps with the input wait
    // ruled out (20 waits a second, none over 70ms: TESTING.md).  Which half of the pump
    // spends the time is the difference between a terminal that cannot drain and a queue
    // that is not being read.  Only a slow pass is worth a line: at 20 ticks a second an
    // unconditional duration log buries the events it was added to put in context.
    const unsigned long tDrain0 = nowMs_();
    atui::net::TurnQueue::Record rec;
    long drawn = 0;
    g_transcript_->beginBatch();
    for( int i = 0; i < 64; ++i )
    {
        if( !g_queue_.pop( rec ) )
            break;
        showRecord_( rec );
        ++drawn;
    }
    g_transcript_->endBatch();
    const long drawMs = (long) ( nowMs_() - tDrain0 );
    if( drawMs >= 100 )
        turnDebug_( "drawslow", drawMs, drawn );

    // A command may have used this terminal while the records above were being
    // written -- its output is piped, but a program that wants a password writes
    // to the controlling terminal, which on OS/2 is the same VIO screen atui is
    // drawing on.  Whatever it put there, the driver never saw, so nothing would
    // send it away again.  One screenful of cells, once, for the privilege.
    if( atui::tools::takeTerminalTouched() )
        repaintScreen_();

    // And the layout the throttling of a streamed answer put off, if its interval
    // has come round.  Without this a stream would stop painting the moment a tick
    // had no records in it.
    g_transcript_->onTick();

    // The question, if the turn is waiting on one.  Modal -- and the answer goes into
    // the queue rather than into the turn, because the thread stepping that turn owns
    // it.  That is what wakes the worker; with no threads it is the next tick's
    // `drive()` that hands the answer over.
    atui::tools::ApprovalRef question;
    // `qtry`/`qtook` because a hang right here has two very different shapes: a
    // takeQuestion that never returns is the queue's mutex held by the worker,
    // while a qtook 0 that repeats is a question that was never parked.  The
    // pair tells them apart without symbols.
    turnDebug_( "qtry", 0, 0 );
    const bool qTaken = g_queue_.takeQuestion( question );
    turnDebug_( "qtook", qTaken ? 1 : 0, 0 );
    if( qTaken )
    {
        // Asked to stop, so do not ask: the answer to a permission question that is
        // not going to be answered is the safe one, and there is no point drawing a
        // box that the tick below is about to quit from under.
        const bool stopping = atui::core::shutdownRequested();
        const int answer = stopping ? apNo : showApprovalDialog_( question );
        g_queue_.answer( !stopping && answer != apNo,
                         !stopping && answer == apSession );
    }

    // Done with this turn's thread if the turn is done: the next prompt asks
    // `running()` whether a turn is in flight, and an unjoined finished one
    // answers yes forever.
    retireTurnThread_();

    g_inStep_ = false;

    const long pumpMs = (long) ( nowMs_() - tPump0 );
    if( pumpMs >= 100 )
        turnDebug_( "pumpslow", pumpMs, drawMs );   // b: what the draw itself took

    // And the running total for this second of answering.  Kept at the very end so
    // that a modal approval box, which runs a nested event loop inside the tick above,
    // is not charged to whichever second it happened to open in.
    noteUiPump_( tPump0, driveMs );
#endif // ATUI_HAVE_NETWORK
}

// Submit one message: everything between "the text is ready" and "the
// thread is running".  Reached from the tvision prompt's Enter and from
// the windowed front's native entry field (pmPromptSubmit below takes the
// field's text).  Answering true/false -- taken, or refused and why not
// visible here -- is what lets each front keep its own promise about the
// text: the tvision prompt keeps it on a refusal, the native field has
// already let go of it and the transcript says "(busy)" in its place.
// --- sessions --------------------------------------------------------------
//
// A session is a conversation you can leave and come back to: the
// transcript's blocks and the model-side turn swap together, and the
// transcript is what the user sees swap.  Everything that changes a
// session refuses to run while a reply is in flight -- the pump writes
// into whatever transcript is on screen, so a switch mid-turn would
// land an answer in the wrong conversation.  This is the same rule
// submitMessage_ applies to two turns at once, stated for the menu.
//
// The store owns titles and blocks; turns are the app's, as
// tui/sessions.h describes.  The pmSess* codes the seam returns are
// the same numbers these verbs return (tui/pmdialogs.h is the
// contract for both fronts).  The SessionOp enum itself is up by the
// menu-bar dispatch that reads it.

bool sessionsBusy_()
{
#ifdef ATUI_HAVE_NETWORK
    if( g_turnThread_.running() )
        return true;
    if( g_turn_ != 0 && g_turn_->busy() )
        return true;
#endif
    return false;
}

const char *sessionOpMessage_( SessionOp op )
{
    switch( op )
    {
    case soBusy:    return "Finish the current reply first.";
    case soNoRow:   return "Pick a session first.";
    case soNoTitle: return "Write a title first.";
    case soFull:    return "Sixteen sessions is what this keeps.";
    default:        return "";
    }
}

void applySessionOp_( SessionOp op )
{
    if( op == soOK )
        return;
    if( g_transcript_ != 0 )
        g_transcript_->appendStatus( sessionOpMessage_( op ) );
}

// The row a session shows with: its ordinal opens the text (identity
// the way the undo list does it, since list boxes sort their rows),
// and the active one says so.
std::string sessionLabel_( std::size_t i )
{
    std::string label = atui::core::toString( (long) ( i + 1 ) ) + ". "
                      + g_sessions_.session( i ).title;
    if( i == g_sessions_.activeIndex() )
        label += "   <- here";
    return label;
}

// Puts the live transcript away in the session that owns it.
void sessionPark_()
{
    if( g_transcript_ != 0 )
        g_transcript_->storeInto( g_sessions_.active().blocks );
}

// Makes the screen the active session: its blocks, its turn, and a
// line saying so -- the transcript is the only place any front can
// say which conversation you are in.
void sessionShowActive_()
{
    if( g_transcript_ == 0 )
        return;
    atui::tui::Session &seat = g_sessions_.active();
#ifdef ATUI_HAVE_NETWORK
    g_turn_ = seat.turn;
#endif
    g_transcript_->restoreFrom( seat.blocks );
    g_transcript_->appendStatus( "(in session \"" + seat.title + "\")" );
}

SessionOp sessionSwitch_( std::size_t i )
{
    if( i >= g_sessions_.count() )
        return soNoRow;
    if( sessionsBusy_() )
        return soBusy;
    if( i == g_sessions_.activeIndex() )
        return soOK;
    sessionPark_();
    g_sessions_.setActive( i );
    sessionShowActive_();
    sessionsChanged_();
    return soOK;
}

// New means "and I want to be in it" -- a new session that left you
// staring at the old one reads as a bug nobody would blame the user
// for.
SessionOp sessionNew_( const std::string &title )
{
    if( sessionsBusy_() )
        return soBusy;
    const std::size_t i = g_sessions_.add( title );
    if( i == atui::tui::SessionStore::kNoSeat )
        return soFull;
    sessionPark_();
    g_sessions_.setActive( i );
    sessionShowActive_();
    sessionsChanged_();
    return soOK;
}

// Renaming needs no busy guard: the turn does not read its session's
// title, and the transcript shows titles only in list rows.
SessionOp sessionRename_( std::size_t i, const std::string &title )
{
    if( i >= g_sessions_.count() )
        return soNoRow;
    if( !g_sessions_.rename( i, title ) )
        return soNoTitle;
    sessionsChanged_();
    return soOK;
}

SessionOp sessionDelete_( std::size_t i )
{
    if( sessionsBusy_() )
        return soBusy;
    if( i >= g_sessions_.count() )
        return soNoRow;
    const bool wasActive = ( i == g_sessions_.activeIndex() );
#ifdef ATUI_HAVE_NETWORK
    delete g_sessions_.session( i ).releaseTurn();
#endif
    g_sessions_.remove( i );
    // The screen belonged to the session that just died; it shows
    // whatever the store made of the seat instead (the next one, or a
    // fresh empty session if that was the last).  If a different
    // session died, the screen is untouched -- including its index,
    // which is why this reads the store rather than the old `i`.
    if( wasActive )
        sessionShowActive_();
    sessionsChanged_();
    return soOK;
}

// The auto title lives until the conversation says what it is about:
// the first message names the session, and after that a title the
// user typed is never touched.
void titleSeatFromMessage_( const std::string &message )
{
    atui::tui::Session &seat = g_sessions_.active();
    if( seat.title != seat.autoTitle )
        return;
    const std::string t = atui::core::titleFromText( message, 40 );
    if( !t.empty() )
    {
        seat.title = t;
        sessionsChanged_();   // the menu row carries the title too
    }
}

bool submitMessage_( const String &msg )
{
    if( g_transcript_ == 0 ) return false;
    if( msg.size() <= 0 ) return false;

#ifdef ATUI_HAVE_NETWORK
    // Turns belong to sessions: the active one gets a turn at its
    // first message and keeps the conversation in it, which is what
    // makes "go back to the other one" mean something to the model
    // and not just to the screen.
    atui::tui::Session &seat = g_sessions_.active();
    if( !seat.turn )
        seat.turn = new atui::net::ChatTurn();
    g_turn_ = seat.turn;

    // Ask about the thread of a finished turn first: `running()` is true until it is
    // joined, and a prompt arriving between the answer and the next tick would
    // otherwise be refused as busy by a program that is nothing but idle.
    retireTurnThread_();

    if( g_turnThread_.running() )
    {
        // Busy: a turn is in flight.  Refusing beats interleaving two conversations,
        // and on the terminal front the text stays in the prompt for the next try.
        g_transcript_->appendStatus( "(busy, try again)" );
        return false;
    }

    // A turn reads its endpoint when it starts, and where the platform has threads it
    // starts on another stack -- so look at the settings here, on the thread that owns
    // the screen.  It fails now, with something the user can act on, instead of as a
    // record from a thread nobody expected; and the provider store, which is built on
    // first use, is not built by whichever thread got there first (PORTING.md, "What a
    // threaded host has to guard").
    if( atui::net::providerSettings().baseUrl.empty() )
    {
        g_transcript_->appendStatus( "(no provider configured - Alt-P)" );
        return false;
    }

    // The turn carries the conversation itself now (only rounds the model actually
    // answered are in it), so the transcript text is no longer fed back as history.
    const std::string message( msg.c_str(), msg.size() );
    g_task_.set( *g_turn_, g_queue_, message );

    // Where the work runs is the platform's business; what runs is the same either
    // way.  With a thread, the turn leaves this stack now -- and the waits that have
    // no non-blocking form, the DNS lookup before the first byte and the child process
    // of a tool call, happen somewhere the screen does not depend on.  Without one,
    // `pumpChat_()` steps the same task from the timer.  A thread the OS refuses (out
    // of memory, out of handles) takes the same fallback rather than failing: the user
    // asked for an answer, not for a report about threads.
    std::string why;
    // Armed before the thread exists, cleared by its first instruction: see
    // TurnTask::armed_ for the window this closes.
    g_task_.arm();
    const bool threaded = atui::core::threadsAvailable()
                          && g_turnThread_.start( g_task_, &why );
    turnDebug_( "ask", (long) message.size(), threaded ? 1 : 0 );
    if( !threaded )
    {
        // No worker will clear the flag; the turn starts on this stack, one way
        // or the other, and there is no thread to wait for either way.
        g_task_.disarm();
        if( !g_turn_->start( message, &g_queue_ ) )
        {
            g_transcript_->appendStatus( "(busy, try again)" );
            return false;
        }
    }

    appendUser_( msg.c_str() );
    titleSeatFromMessage_( message );
#else
    String reply = g_stub_->ask( msg, g_history_ );
    appendUser_( msg.c_str() );
    appendReply_( reply.c_str() );
    titleSeatFromMessage_( std::string( msg.c_str() ) );
#endif
    return true;
}

// Enter in the tvision prompt: take the field's text and submit it, then
// collapse the prompt for the next input.  A refusal (false) leaves the
// text where it is, the way it always has: what was not asked can be
// asked again.  The native front clears its entry field as the Enter goes
// down (hardwspm.cpp), so this clearing half belongs to the front that
// still has a view to clear.
void processMessage_()
{
    if( g_prompt_ == 0 ) return;

    std::string text = g_prompt_->text();
    String msg( text.c_str() );
    if( msg.size() <= 0 ) return;

    if( !submitMessage_( msg ) )
        return;

    // Clear the prompt (collapses it back to a single row) for the next input.
    g_prompt_->clear();
    relayoutPanels_();
    g_prompt_->drawView();
}

/* The windowed front's native entry field (src/tui/pmdialogs.h), three
   keys' worth: the driver's subclassed entry procedure recognizes them
   and hands the meanings here, because the application owns the answers
   -- what a submit does, which way PgUp pages, what Ctrl-T folds.  They
   are defined in every build, the way pmTranscriptExtent and
   pmTranscriptJump are: in a console build they are three functions
   nobody calls, and the link never notices them. */
extern "C" void pmPromptSubmit( const char *text )
{
    if( text == 0 )
        return;
    const String msg( text );
    if( !submitMessage_( msg )
        && gPmDialogs != 0 && gPmDialogs->status != 0 )
        {
        // Refusals say why on the status band — busy, no provider --
        // because a silent false from here looked exactly like a dead
        // Enter key (the 1:34a session: the driver logged the submit,
        // the screen showed nothing).
        gPmDialogs->status( "submit refused" );
        return;
        }
    updateProviderStatus_();    // the band is the session's dashboard:
}                               // it says provider and mode again

extern "C" void pmTranscriptPage( int direction )
{
    if( g_transcript_ != 0 )
        g_transcript_->pageBy( direction );
}

extern "C" void pmToggleThinking( void )
{
    if( g_transcript_ != 0 )
        g_transcript_->toggleThinkingAll();
}

// The About box's words, one copy for both tellers: the tvision box below
// and the PM message box, which has no other way to read them (pmdlg.cpp
// asks through pmAboutText).  The wrap notes of showHelp still apply --
// lines under its wrap column, and lengthening them means resizing the box.
static const char kAboutText[] =
    "atui - AI development TUI (M2)\n"
    "Streaming chat with tool calling.\n"
    "\n"
    "Switch model picks the provider; Alt-P edits them,\n"
    "Alt-T the theme, Ctrl-T a thinking block, and Alt-U\n"
    "lists the files atui changed so one can go back.\n"
    "\n"
    "Nothing outside this project is written unasked, and\n"
    "a command runs without atui's own credentials.";

void TApp::showHelp()
{
    // A windowed front with a native About box shows that instead (eFTE's
    // pattern: a message box is a dialog, and an About is a message).
    if( gPmDialogs && gPmDialogs->about && gPmDialogs->about() )
        return;

    TDialog *d = new TDialog( TRect( 12, 9, 72, 24 ), "atui - About" );
    // TStaticText wraps at the box width and then clips to its height, so every
    // line here is under the wrap column and the nine rows they make fit the box.
    // Lengthening this text means widening or growing the dialog, not adding a
    // line: a dropped sentence in an About box looks like a program with less to
    // say than it has.
    d->insert( new TStaticText( TRect( 3, 2, d->size.x - 2, d->size.y - 3 ),
        kAboutText ) );
    TButton *b = new TButton( TRect( 0, 0, 14, 3 ), "OK", cmCancel, bfNormal );
    d->insert( b );
    b->moveTo( (d->size.x - b->size.x) / 2, d->size.y - 3 );

#ifdef ATUI_DEBUG_KEYS
    g_keylog << "showHelp: size=(" << d->size.x << "," << d->size.y
             << ") btn y=" << b->origin.y << "\n";
    g_keylog.flush();
#endif
    execDialog_( d );
    destroy( d );
#ifdef ATUI_DEBUG_KEYS
    g_keylog << "showHelp: done\n";
    g_keylog.flush();
#endif
}

// Copy text into a TInputLine (fills its buffer to maxLen, as setData expects).
static void setInput_( TInputLine *line, const std::string &text )
{
    std::string rec( line->maxLen, '\0' );
    size_t n = text.size() < (size_t) line->maxLen ? text.size() : (size_t) line->maxLen;
    std::memcpy( &rec[0], text.data(), n );
    line->setData( &rec[0] );
}

// Duplicate a std::string into a fresh new char[] (TStringCollection::freeItem
// releases its items with delete[], so plain strdup would be a mismatch).
static char *dupStr_( const std::string &s )
{
    char *p = new char[ s.size() + 1 ];
    std::memcpy( p, s.data(), s.size() );
    p[ s.size() ] = '\0';
    return p;
}

// --- switch model -------------------------------------------------------------
//
// The "Switch model" menu-bar dropdown lists one entry per provider: the model
// that provider is configured to use. Picking an entry makes that provider
// active (its configured model comes with it), so switching is one click and
// the list stays short instead of showing every model a server happens to
// offer. Creating or editing providers stays under Options > Providers.
//
// TVision reads TMenuItem::subMenu each time a menu opens and ~TMenu() releases
// the old item chain, so refreshing means "build a new submenu, delete the
// previous one". Commands encode the index of the picked provider.

// Menu label text: drops TVision's '~' hot-key marker (a model id may contain
// one) and caps the length so the dropdown stays readable.
static std::string menuText_( const std::string &text, size_t maxLen = 52 )
{
    std::string out;
    for( size_t i = 0; i < text.size() && out.size() < maxLen; ++i )
        if( text[i] != '~' ) out += text[i];
    return out;
}

// Collects generated items into a chain and hands it to a TMenu (which then
// owns and deletes them).
class MenuBuilder
{
public:
    // In the constructor, not at the members: `= 0` on a member is C++11.
    MenuBuilder()
        : head_( 0 ), link_( &head_ )
    {
    }

    void add( TMenuItem *item ) { *link_ = item; link_ = &item->next; }
    void sep()                  { add( &newLine() ); }
    TMenu *finish()
    {
        TMenu *m = new TMenu();
        m->items = head_;
        m->deflt = head_;
        return m;
    }

private:
    TMenuItem  *head_;
    TMenuItem **link_;
};

// "model  (provider)" for one provider index: the text of a row in every
// rendering of the switch-model list -- the menu dropdown, its windowed
// dialog twin, and the PM list box.  A provider with no model set shows its
// name, so an entry is never blank; the active one carries the "* " mark.
static std::string switchModelLabel_( int index )
{
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return std::string();
    const std::string model =
        all[index].model.empty() ? all[index].name : all[index].model;
    return std::string( (std::size_t) index ==
                            atui::net::activeProviderIndex() ? "* " : "  " )
        + menuText_( model ) + "  (" + menuText_( all[index].name, 20 ) + ")";
}

// "model  (provider)" per provider, the active one marked with '*'. A provider
// with no model set shows its name, so an entry is never blank.
TMenu *buildSwitchModelMenu_()
{
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();

    MenuBuilder mb;
    for( std::size_t i = 0; i < all.size() && (int) i < kMaxSwitchModels; ++i )
    {
        const std::string label = switchModelLabel_( (int) i );
        // TKey( ... ) spelled out: kbNoKey is a constant whose value is 0, and in
        // C++98 that makes it a null pointer constant as well, which would leave
        // the TMenu* overload of this constructor looking like an equally good
        // answer.  (C++11 narrowed what counts, so newer compilers do not see the
        // second choice at all.)
        mb.add( new TMenuItem( label.c_str(),
                               (ushort) ( CmdSwitchModelBase + (int) i ),
                               TKey( kbNoKey ) ) );
    }
    return mb.finish();
}

static void setSubMenu_( TMenuItem *item, TMenu *menu )
{
    if( item == 0 ) return;
    TMenu *old = item->subMenu;
    item->subMenu = menu;
    delete old;
}

// Rebuilds the dropdown from the store. Called after any change to the store,
// from the event loop only (never while that menu is open).
void refreshSwitchModelMenu_()
{
    // No menu bar (the windowed front), nothing to hold the dropdown: building
    // it would hand setSubMenu_ a menu with nowhere to put it, and the menu
    // would leak on every refresh.
    if( TProgram::menuBar == 0 ) return;
    setSubMenu_( g_switchModelMenu_, buildSwitchModelMenu_() );
    TProgram::menuBar->drawView();
}

// The Sessions dropdown: the door to the dialog first, then every
// conversation one click away.  The star is the same one the dialog
// rows carry ("<-" has no room in a menu), and the ordinal matches
// the dialog's numbered rows, so a person who saw the list once can
// count from memory.
TMenu *buildSessionsMenu_()
{
    MenuBuilder mb;
    mb.add( new TMenuItem( "Manage...", CmdSessions, TKey( kbNoKey ),
                           hcNoContext, "the dialog: new, rename, delete" ) );
    mb.sep();
    for( std::size_t i = 0;
         i < g_sessions_.count() &&
         (int) i < (int) atui::tui::SessionStore::kMaxSessions; ++i )
    {
        const std::string label =
            std::string( i == g_sessions_.activeIndex() ? "* " : "  " )
            + atui::core::toString( (long) ( i + 1 ) ) + ". "
            + g_sessions_.session( i ).title;
        mb.add( new TMenuItem( label.c_str(),
                               (ushort) ( CmdSessionBase + (int) i ),
                               TKey( kbNoKey ) ) );
    }
    return mb.finish();
}

// Rebuilt after every change to the store -- new, rename, delete,
// switch, and the auto-title the first message earns -- from the
// event loop only, never while the menu is open.
void refreshSessionsMenu_()
{
    if( TProgram::menuBar == 0 ) return;   // the windowed front
    setSubMenu_( g_sessionsMenu_, buildSessionsMenu_() );
    TProgram::menuBar->drawView();
}

void sessionsChanged_()
{
    refreshSessionsMenu_();
    // The windowed front has no tvision menu to rebuild; its menu
    // bar is the resource's, and the driver fills the rows the store
    // holds (see pmSessionsMenuChangedKit in hardwspm.cpp).
    if( gPmDialogs != 0 && gPmDialogs->sessionsMenuChanged != 0 )
        gPmDialogs->sessionsMenuChanged();
}

// Status line: what a message will actually be sent to. TStatusLine lays its
// items out from their text on every draw, so rewriting the string and
// redrawing is enough.
// The two status texts, composed apart from who wears them: the tvision
// status line puts each in its own item, and the windowed front concatenates
// them onto its native one.  Composing once keeps the two fronts from ever
// disagreeing about what the status says.
static std::string providerStatusText_()
{
    const atui::net::ProviderSettings &p = atui::net::providerSettings();
    // The model id usually comes from the server's /models, and a server that writes
    // UTF-8 should not be able to put a broken glyph in the one place that is always
    // on screen.
    return atui::tui::foldForTerminal(
        " " + menuText_( p.name, 16 ) + " | " + menuText_( p.model, 24 ) + " " );
}

static std::string permissionStatusText_()
{
    const atui::tools::PermissionMode mode = atui::tools::permissionMode();
    std::string text = " perm: asks first ";
    if( mode == atui::tools::pmExact )
        text = " perm: in-project ok, asks outside ";
    else if( mode == atui::tools::pmAgent )
        text = atui::tools::permissionJudge()
            ? " perm: in-project ok, a model checks the rest "
            : " perm: in-project ok, asks about commands ";
    return text;
}

// The native status line (the kit's, src/tui/pmdialogs.h): one string, the
// two texts and the one hint that survives the native menu bar.  The menu
// owns the Alt chords now, so this says the one thing the menu cannot:
// which key folds the thinking blocks.
static void pushNativeStatus_()
{
    if( gPmDialogs == 0 || gPmDialogs->status == 0 )
        return;
    const std::string line = providerStatusText_() + permissionStatusText_()
                           + " Ctrl-T thinking";
    gPmDialogs->status( line.c_str() );
}

void updateProviderStatus_()
{
    const std::string text = providerStatusText_();
    if( THardwareInfo::windowed() )
    {
        pushNativeStatus_();
        return;
    }
    if( g_statusProvider_ == 0 ) return;
    delete[] g_statusProvider_->text;
    g_statusProvider_->text = newStr( text.c_str() );
    if( TProgram::statusLine ) TProgram::statusLine->drawView();
}

// Status line: the permission mode, in words a user can act on. "agent" is only
// claimed when there is a model to ask - in a build without one, or before the
// agent is installed, the honest label is the one that describes what will
// actually happen, which is being asked.
void updatePermissionStatus_()
{
    const std::string text = permissionStatusText_();
    if( THardwareInfo::windowed() )
    {
        pushNativeStatus_();
        return;
    }
    if( g_statusPermission_ == 0 ) return;
    delete[] g_statusPermission_->text;
    g_statusPermission_->text = newStr( text.c_str() );
    if( TProgram::statusLine ) TProgram::statusLine->drawView();
}

// "Switch model" entry: activate the picked provider; the model configured for
// it becomes the model used.
void pickSwitchModel_( int index )
{
    if( index < 0 || (std::size_t) index >= atui::net::providers().size() )
        return;
    atui::net::setActiveProvider( (std::size_t) index );
    atui::settings::saveAll();
    refreshSwitchModelMenu_();
    updateProviderStatus_();
    focusInput_();
}

// A list box that "selects" on a single mouse click. The stock TListBox only
// fires selectItem() on double-click / Space; here a single click picks the
// model immediately (the dialog reacts to the cmListItemSelected broadcast).
class ModelListBox : public TListBox
{
public:

    ModelListBox( const TRect& bounds, ushort aNumCols, TScrollBar *aScrollBar )
        : TListBox( bounds, aNumCols, aScrollBar ) {}

    virtual void handleEvent( TEvent& event )
    {
        bool press = ( event.what == evMouseDown ) &&
                     !( event.mouse.eventFlags & meDoubleClick );
        TListBox::handleEvent( event );   // moves focus to the clicked row
        // Rely on the viewer's own focus tracking (it maps the click to an
        // item); a single click selects immediately.
        if( press && focused >= 0 && focused < range )
            selectItem( focused );
    }
};

// The windowed front's "Switch model".  On VIO the model list is a dropdown
// in the menu bar; the PM front has no tvision menu bar (its menus are the
// desktop's), so the same list comes up as a dialog -- same entries, same
// label grammar as buildSwitchModelMenu_, same pickSwitchModel_ behind them,
// and a single click lands the pick.
class SwitchModelDialog : public TDialog
{
public:
    SwitchModelDialog( const TRect &bounds, TStringView title )
        : TWindowInit( &TDialog::initFrame ),
          TDialog( bounds, title )
    {
    }

    virtual void handleEvent( TEvent &event )
    {
        // Picking is the whole reason this dialog exists: the list's
        // cmListItemSelected (a click, or Space on the focused row) closes it
        // with success, and the caller reads the row back.
        if( event.what == evBroadcast &&
            event.message.command == cmListItemSelected )
        {
            endModal( cmOK );
            clearEvent( event );
            return;
        }
        TDialog::handleEvent( event );
    }
};

void showSwitchModelDialog_()
{
    // A windowed front shows PM's list box instead (pmdlg.cpp); the same
    // app callbacks feed both, and the same pickSwitchModel_ lands.
    if( gPmDialogs && gPmDialogs->switchModel && gPmDialogs->switchModel() )
        return;

    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    int count = (int) all.size();
    if( count > kMaxSwitchModels ) count = kMaxSwitchModels;
    if( count == 0 ) return;
    const int active = (int) atui::net::activeProviderIndex();

    const int rows = count < 12 ? count : 12;
    SwitchModelDialog *d = new SwitchModelDialog( TRect( 0, 0, 46, rows + 5 ),
                                                  "Switch model" );
    d->options |= ofCentered;
    d->insert( new TStaticText( TRect( 3, 1, 43, 2 ),
                                "Send to which provider and model:" ) );

    TScrollBar *sb = new TScrollBar( TRect( 43, 2, 44, rows + 2 ) );
    d->insert( sb );
    ModelListBox *list = new ModelListBox( TRect( 3, 2, 43, rows + 2 ), 1, sb );
    TStringCollection *coll = new TStringCollection( 4096, 32 );
    for( int i = 0; i < count; ++i )
        coll->insert( dupStr_( switchModelLabel_( i ) ) );
    list->newList( coll );
    ushort sel = ( active >= 0 && active < count ) ? (ushort) active : (ushort) 0;
    list->setData( &sel );
    d->insert( list );

    d->insert( new TButton( TRect( 18, rows + 2, 28, rows + 4 ), "Cancel",
                            cmCancel, bfNormal ) );
    d->select();    // the list gets the focus: arrows, then Space or Enter

    if( execDialog_( d ) == cmOK )
    {
        ushort which = 0xFFFF;
        list->getData( &which );
        if( which < (ushort) count )
            pickSwitchModel_( which );
    }
    TObject::destroy( d );
}

/* --------------------------------------------------------------------------
 * The C interface of the PM front's native dialogs (src/tui/pmdialogs.h).
 * The dialogs live in the driver's tree (pmdlg.cpp) and bring UI only:
 * every fact they show or change is fetched and applied here, where the
 * tvision dialogs already keep it.  Each pair -- tvision dialog and native
 * one -- shares these, which is what keeps them telling the same story.
 */
extern "C" {

const char *pmAboutText( void )
{
    return kAboutText;
}

int pmThemeCurrent( void )
{
    return currentTheme() == ThemeDark ? 1 : 0;
}

void pmThemeApply( int which )
{
    // The same three things the tvision picker's OK button does: set,
    // repaint the screen in the new palette, persist.  setScreenMode is
    // the application's (a non-static member -- re-renders with whatever
    // palette the theme now says); the mode itself does not change.
    if( setTheme( which == 0 ? ThemeClassic : ThemeDark )
        && TProgram::application != 0 )
        TProgram::application->setScreenMode( TScreen::screenMode );
    atui::settings::saveAll();
}

int pmModelCount( void )
{
    int n = (int) atui::net::providers().size();
    return n > kMaxSwitchModels ? kMaxSwitchModels : n;
}

const char *pmModelLabel( int index )
{
    // One reused string: the PM list box copies the text at LM_INSERTITEM,
    // and the dialog reads the list top to bottom, so no two answers are
    // ever alive at once.
    static std::string s;
    s = switchModelLabel_( index );
    return s.c_str();
}

int pmModelActive( void )
{
    return (int) atui::net::activeProviderIndex();
}

void pmModelChosen( int index )
{
    pickSwitchModel_( index );
}

} /* extern "C" */

// Options > Providers dialog: manage the provider list (OpenAI-compatible
// endpoints). The list box on the left picks which provider the fields describe;
// "+ New" / "- Delete" / "Make active" and clicking a model act on the store
// immediately (and persist), while the fields themselves are written on OK.
//
// "Available models" is filled from the server's GET /models endpoint (a
// tvision TListBox + TScrollBar, the tvdemo fileview/listdlg pattern) and
// cached on the provider, so the box is not empty offline. Fetching needs
// the network build; otherwise the box stays empty and the status line says why.
enum { CmdProviderAdd = 2013, CmdProviderDel = 2014, CmdProviderActive = 2015 };

class ProvidersDialog : public TDialog
{
public:

    // Zeroed in the constructor: `= 0` on a member is C++11.  The fields a
    // dialog does not build stay null, and the code below tests for that.
    int            editing;         // provider the fields describe
    TInputLine    *name;
    TInputLine    *url;
    TInputLine    *key;
    TInputLine    *model;
    TInputLine    *temp;
    TCheckBoxes   *resend;
    TListBox      *providerList;
    TListBox      *modelList;
    TStaticText   *status;
    TRect          statusRect;

    ProvidersDialog();

    void loadProviderList();     // provider names, '*' marking the active one
    void loadFields();           // fields <- providers()[editing]
    void loadModelList();        // model box <- providers()[editing].models
    void refreshModels();        // GET /models with the URL/Key as typed
    void setStatus( const std::string &text );
    void commitFields();         // fields -> providers()[editing]

    virtual void handleEvent( TEvent& event );
};

// Reads one row of a list box into a string.
static std::string listRow_( TListBox *box, short row )
{
    char buf[ 160 ];
    buf[ 0 ] = '\0';
    if( box && row >= 0 )
    {
        box->getText( buf, row, sizeof buf - 1 );
        buf[ sizeof buf - 1 ] = '\0';
    }
    return std::string( buf );
}

// The store index a provider-list row stands for. TListBox items come back
// sorted (TStringCollection), so a row number is not a provider index: the row
// text (minus the active marker) is what identifies the entry.
static int providerRowToIndex_( TListBox *box, short row )
{
    std::string text = listRow_( box, row );
    while( !text.empty() && text[0] == ' ' ) text.erase( text.begin() );
    while( !text.empty() && ( text[text.size() - 1] == ' ' ||
                              text[text.size() - 1] == '*' ) )
        text.erase( text.end() - 1 );

    const std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    for( std::size_t i = 0; i < all.size(); ++i )
        if( all[i].name == text )
            return (int) i;
    return -1;
}

// The row of a list box holding 'text' (or -1), so a selection can be restored
// without assuming the items kept their insertion order.
static short listRowFor_( TListBox *box, const std::string &text )
{
    TCollection *items = box ? box->list() : 0;
    if( !items ) return -1;
    for( short i = 0; i < items->getCount(); ++i )
    {
        std::string row = listRow_( box, i );
        while( !row.empty() && row[0] == ' ' ) row.erase( row.begin() );
        while( !row.empty() && ( row[row.size() - 1] == ' ' ||
                                 row[row.size() - 1] == '*' ) )
            row.erase( row.end() - 1 );
        if( row == text ) return i;
    }
    return -1;
}

// The provider the fields currently describe (clamped to the store).
static std::size_t editingIndex_( const ProvidersDialog *d )
{
    const std::size_t n = atui::net::providers().size();
    if( d->editing < 0 || (std::size_t) d->editing >= n )
        return atui::net::activeProviderIndex();
    return (std::size_t) d->editing;
}

ProvidersDialog::ProvidersDialog()
    : TWindowInit( &TDialog::initFrame ),
      TDialog( TRect( 0, 0, 72, 25 ), "Options - Providers" ),
      editing( 0 ), name( 0 ), url( 0 ), key( 0 ), model( 0 ), temp( 0 ),
      resend( 0 ), providerList( 0 ), modelList( 0 ), status( 0 )
{
    options |= ofCentered;

    insert( new TStaticText( TRect( 3, 1, size.x - 3, 2 ),
        "Pick a provider or a model to switch it now; OK saves the fields." ) );

    // --- providers (click to edit one) -------------------------------------
    TScrollBar *psb = new TScrollBar( TRect( 30, 3, 31, 9 ) );
    insert( psb );
    providerList = new ModelListBox( TRect( 3, 3, 30, 9 ), 1, psb );
    providerList->newList( new TStringCollection( 4096, 32 ) );
    insert( providerList );

    insert( new TButton( TRect( 34, 3, 48, 5 ), "+ ~N~ew",
                         CmdProviderAdd, bfNormal ) );
    insert( new TButton( TRect( 50, 3, 64, 5 ), "- ~D~elete",
                         CmdProviderDel, bfNormal ) );
    insert( new TButton( TRect( 34, 6, 50, 8 ), "Make ~a~ctive",
                         CmdProviderActive, bfNormal ) );

    // --- fields of the provider being edited -------------------------------
    name  = new TInputLine( TRect( 10, 10, size.x - 3, 11 ), 64 );
    url   = new TInputLine( TRect( 10, 11, size.x - 3, 12 ), 128 );
    key   = new TInputLine( TRect( 10, 12, size.x - 3, 13 ), 64 );
    model = new TInputLine( TRect( 10, 13, 44, 14 ), 128 );
    temp  = new TInputLine( TRect( 51, 13, 58, 14 ), 8 );

    insert( new TLabel( TRect( 3, 10, 9, 11 ), "~N~ame", name ) );
    insert( name );
    insert( new TLabel( TRect( 3, 11, 9, 12 ), "~U~rl", url ) );
    insert( url );
    insert( new TLabel( TRect( 3, 12, 9, 13 ), "~K~ey", key ) );
    insert( key );
    insert( new TLabel( TRect( 3, 13, 9, 14 ), "~M~odel", model ) );
    insert( model );
    insert( new TLabel( TRect( 46, 13, 51, 14 ), "~T~emp", temp ) );
    insert( temp );

    resend = new TCheckBoxes( TRect( 3, 14, 44, 15 ),
        new TSItem( "~R~esend thinking in history", NULL ) );
    insert( resend );

    // --- models of the provider being edited -------------------------------
    insert( new TStaticText( TRect( 3, 16, 22, 17 ), "Available models" ) );
    insert( new TButton( TRect( size.x - 18, 15, size.x - 3, 17 ),
                         "~R~efresh", CmdRefreshModels, bfNormal ) );

    TScrollBar *sb = new TScrollBar( TRect( size.x - 4, 16, size.x - 3, 21 ) );
    insert( sb );
    modelList = new ModelListBox( TRect( 3, 16, size.x - 5, 21 ), 1, sb );
    modelList->newList( new TStringCollection( 4096, 32 ) );
    insert( modelList );

    statusRect = TRect( 3, 21, size.x - 3, 22 );
    setStatus( "" );

    TButton *ok     = new TButton( TRect( 20, 22, 34, 24 ), "OK",
                                   cmOK, bfDefault );
    TButton *cancel = new TButton( TRect( 36, 22, 50, 24 ), "Cancel",
                                   cmCancel, bfNormal );
    insert( ok );
    insert( cancel );
}

// Rebuilds the provider box: one row per provider, '*' marking the active one.
void ProvidersDialog::loadProviderList()
{
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    const std::size_t active = atui::net::activeProviderIndex();

    TStringCollection *coll = new TStringCollection( 4096, 32 );
    for( std::size_t i = 0; i < all.size(); ++i )
        coll->insert( dupStr_( all[i].name + ( i == active ? " *" : "" ) ) );
    providerList->newList( coll );

    if( !all.empty() )
    {
        const std::size_t keep = editingIndex_( this );
        editing = (int) keep;
        const short row = listRowFor_( providerList, all[ keep ].name );
        if( row >= 0 ) providerList->focusItem( row );
    }
}

void ProvidersDialog::loadFields()
{
    if( atui::net::providers().empty() ) return;
    editing = (int) editingIndex_( this );
    const atui::net::ProviderSettings &p = atui::net::providers()[ editing ];

    setInput_( name, p.name );
    setInput_( url, p.baseUrl );
    setInput_( key, p.apiKey );
    setInput_( model, p.model );
    char tbuf[ 16 ];
    std::snprintf( tbuf, sizeof tbuf, "%.2f", p.temperature );
    setInput_( temp, tbuf );
    ushort rinit = p.thinkingResend ? 1 : 0;
    resend->setData( &rinit );
    loadModelList();
}

void ProvidersDialog::loadModelList()
{
    TStringCollection *coll = new TStringCollection( 4096, 32 );
    std::string selected;
    if( !atui::net::providers().empty() )
    {
        const atui::net::ProviderSettings &p =
            atui::net::providers()[ editingIndex_( this ) ];
        selected = p.model;
        for( std::vector<std::string>::const_iterator it = p.models.begin();
             it != p.models.end(); ++it )
        {
            coll->insert( dupStr_( atui::tui::foldForTerminal( *it ) ) );
        }
    }
    modelList->newList( coll );
    const short row = listRowFor_( modelList, selected );
    if( row >= 0 ) modelList->focusItem( row );
}

void ProvidersDialog::setStatus( const std::string &text )
{
    if( status )
    {
        destroy( status );
        status = 0;
    }
    const std::string shown = atui::tui::foldForTerminal( text );
    status = new TStaticText( statusRect, shown.c_str() );
    insert( status );
    status->drawView();
}

// Writes the fields back to the provider being edited. Names stay unique (they
// double as the config section ids), and a hand-typed model id is added to the
// provider's list so it is offered again next time.
void ProvidersDialog::commitFields()
{
    if( atui::net::providers().empty() ) return;
    atui::net::ProviderSettings &p = atui::net::providers()[ editingIndex_( this ) ];

    const std::string n( name->data ), u( url->data ), k( key->data ),
                      m( model->data ), tv( temp->data );
    if( !n.empty() && n != p.name )
    {
        if( atui::net::findProvider( n ) ) p.name = atui::net::uniqueProviderName( n );
        else                               p.name = n;
    }
    if( !u.empty() ) p.baseUrl = u;
    p.apiKey = k;                       // clearing the key is allowed
    atui::net::selectModel( p, m );
    if( !tv.empty() )
    {
        double x = std::atof( tv.c_str() );
        if( x >= 0.0 ) p.temperature = x;
    }
    ushort rval = 0;
    resend->getData( &rval );
    p.thinkingResend = ( rval & 0x0001 ) != 0;
}

void ProvidersDialog::refreshModels()
{
    std::string u( url->data );
    std::string k( key->data );
    // Trim trailing whitespace/newline that can slip into the input buffer.
    // Index and erase, not back()/pop_back(): Watcom's std::string has neither
    // (measured; its member list stops at push_back).
    while( !u.empty() && ( u[u.size() - 1] == ' ' || u[u.size() - 1] == '\r' ||
                           u[u.size() - 1] == '\n' ) )
        core::eraseFrom( u, u.size() - 1 );

    std::vector<std::string> ids;
    std::string err;
    bool fetched = false;
#ifdef ATUI_HAVE_NETWORK
    fetched = atui::net::fetchModels( u, k, ids, err );
#endif

    if( !fetched )
    {
        modelList->newList( new TStringCollection( 4096, 32 ) );
#ifdef ATUI_HAVE_NETWORK
        setStatus( "Refresh failed: " + err );
#else
        (void) u; (void) k;
        setStatus( "Model list needs a network build." );
#endif
        return;
    }

    // Cache the list on the provider being edited (so it is available offline),
    // keeping whatever the Model field currently says.
    if( !atui::net::providers().empty() )
    {
        atui::net::ProviderSettings &p =
            atui::net::providers()[ editingIndex_( this ) ];
        const std::string want( model->data );
        if( !want.empty() ) p.model = want;   // keep what the field says
        atui::net::setModels( p, ids );
        setInput_( model, p.model );
        loadModelList();
    }
    // Built as text rather than with snprintf's %zu: that length modifier is a
    // C99-ism and Watcom's printf does not have it (it would print a count of
    // zero, which is a convincing wrong answer).
    setStatus( atui::core::toString( (unsigned long) ids.size() ) +
               " model(s) loaded." );
}

void ProvidersDialog::handleEvent( TEvent& event )
{
    if( event.what == evCommand )
    {
        switch( event.message.command )
        {
            case CmdRefreshModels:
                refreshModels();
                clearEvent( event );
                return;

            case CmdProviderAdd:
                commitFields();
                editing = (int) atui::net::addProvider( "provider" );
                atui::settings::saveAll();
                loadProviderList();
                loadFields();
                setStatus( "Created " + atui::net::providers()[ editing ].name +
                           ": set its URL and key." );
                clearEvent( event );
                return;

            case CmdProviderDel:
                if( !atui::net::removeProvider( editingIndex_( this ) ) )
                    setStatus( "Cannot delete the only provider." );
                else
                {
                    editing = (int) editingIndex_( this );
                    atui::settings::saveAll();
                    loadProviderList();
                    loadFields();
                    setStatus( "Provider deleted." );
                }
                clearEvent( event );
                return;

            case CmdProviderActive:
                commitFields();
                atui::net::setActiveProvider( editingIndex_( this ) );
                atui::settings::saveAll();
                loadProviderList();
                setStatus( "Active provider: " +
                           atui::net::providers()[ editingIndex_( this ) ].name );
                clearEvent( event );
                return;

            default:
                break;
        }
    }
    else if( event.what == evBroadcast &&
             event.message.command == cmListItemSelected )
    {
        if( event.message.infoPtr == (void *) providerList )
        {
            // Editing another provider: its stored values replace the fields.
            const int row = providerRowToIndex_( providerList,
                                                providerList->focused );
            if( row >= 0 )
            {
                commitFields();
                editing = row;
                loadFields();
                setStatus( "Editing " + atui::net::providers()[ row ].name );
            }
            clearEvent( event );
            return;
        }
        if( event.message.infoPtr == (void *) modelList )
        {
            const std::string picked = listRow_( modelList, modelList->focused );
            if( !picked.empty() )
            {
                setInput_( model, picked );
                if( !atui::net::providers().empty() )
                {
                    atui::net::selectModel(
                        atui::net::providers()[ editingIndex_( this ) ], picked );
                    atui::settings::saveAll();
                }
                setStatus( "Model: " + picked );
            }
            clearEvent( event );
            return;
        }
    }
    TDialog::handleEvent( event );
}

// Options > Providers: configure the remote endpoints (see ProvidersDialog).
void showProvidersDialog_()
{
    // A windowed front with the native editor shows that instead; the
    // tvision box stays the reference implementation for every front
    // without the twin.  The post-dialog refresh lives in the caller
    // (TApp::showProviders), so both paths end the same way.
    if( gPmDialogs && gPmDialogs->providers && gPmDialogs->providers() )
        return;

    ProvidersDialog *d = new ProvidersDialog();
    d->editing = (int) atui::net::activeProviderIndex();
    d->loadProviderList();
    d->loadFields();
    if( atui::net::providerSettings().models.empty() ) d->refreshModels();

    if( execDialog_( d ) == cmOK )
    {
        d->commitFields();
        atui::settings::saveAll();
    }
    TObject::destroy( d );
}

void TApp::showProviders()
{
    showProvidersDialog_();
    refreshSwitchModelMenu_();
    updateProviderStatus_();
    focusInput_();
}

/* The providers editor's data path for a native PM twin (pmdialogs.h).
   The split of who persists when mirrors the tvision handlers exactly:
   field edits land only when OK commits (pmProvSet + pmProvSave),
   New/Delete/Make-active and a model pick persist on the spot, and
   Refresh touches memory only.  commitFields' semantics are copied
   whole -- an empty name or url means "leave it alone", clearing the
   key is a real answer, temperature is text parsed with atof, and an
   unlisted model id appends itself to the list on the way in. */
static void copyField_( const std::string &src, char *dst, std::size_t cap )
{
    if( cap == 0 )
        return;
    std::size_t n = src.size();
    if( n > cap - 1 )
        n = cap - 1;
    if( n > 0 )
        memcpy( dst, src.data(), n );
    dst[n] = '\0';
}

extern "C" int pmProvCount( void )
{
    return (int) atui::net::providers().size();
}

extern "C" int pmProvActive( void )
{
    return (int) atui::net::activeProviderIndex();
}

extern "C" const char *pmProvName( int index )
{
    static std::string s;
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return "";
    s = all[index].name;
    return s.c_str();
}

extern "C" void pmProvGet( int index, PmProvider *out )
{
    if( out == 0 )
        return;
    memset( out, 0, sizeof( *out ) );
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return;
    const atui::net::ProviderSettings &p = all[index];
    copyField_( p.name, out->name, sizeof( out->name ) );
    copyField_( p.baseUrl, out->baseUrl, sizeof( out->baseUrl ) );
    copyField_( p.apiKey, out->apiKey, sizeof( out->apiKey ) );
    copyField_( p.model, out->model, sizeof( out->model ) );
    std::snprintf( out->temperature, sizeof( out->temperature ), "%.2f",
                   p.temperature );
    out->resendThinking = p.thinkingResend ? 1 : 0;
}

extern "C" void pmProvSet( int index, const PmProvider *in )
{
    if( in == 0 )
        return;
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( all.empty() )
        return;
    if( index < 0 || (std::size_t) index >= all.size() )
        index = (int) atui::net::activeProviderIndex();
    atui::net::ProviderSettings &p = all[index];

    const std::string n( in->name ), u( in->baseUrl ), k( in->apiKey ),
                      m( in->model ), tv( in->temperature );
    if( !n.empty() && n != p.name )
    {
        if( atui::net::findProvider( n ) )
            p.name = atui::net::uniqueProviderName( n );
        else
            p.name = n;
    }
    if( !u.empty() )
        p.baseUrl = u;
    p.apiKey = k;                       // clearing the key is allowed
    atui::net::selectModel( p, m );
    if( !tv.empty() )
    {
        double x = std::atof( tv.c_str() );
        if( x >= 0.0 )
            p.temperature = x;
    }
    p.thinkingResend = ( in->resendThinking & 0x0001 ) != 0;
}

extern "C" void pmProvSave( void )
{
    atui::settings::saveAll();
}

extern "C" int pmProvAdd( void )
{
    const std::size_t i = atui::net::addProvider( "provider" );
    atui::settings::saveAll();
    return (int) i;
}

extern "C" int pmProvDelete( int index )
{
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= (int) all.size() )
        return 0;
    if( !atui::net::removeProvider( (std::size_t) index ) )
        return 0;                       // the last one refuses
    atui::settings::saveAll();
    return 1;
}

extern "C" void pmProvSetActive( int index )
{
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return;
    atui::net::setActiveProvider( (std::size_t) index );
    atui::settings::saveAll();
}

extern "C" int pmProvModelCount( int index )
{
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return 0;
    return (int) all[index].models.size();
}

extern "C" const char *pmProvModelName( int index, int model )
{
    static std::string s;
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return "";
    const std::vector<std::string> &m = all[index].models;
    if( model < 0 || (std::size_t) model >= m.size() )
        return "";
    s = atui::tui::foldForTerminal( m[model] );  // the rows are folded,
    return s.c_str();                             // pick returns them folded
}

extern "C" void pmProvPickModel( int index, const char *model )
{
    if( model == 0 || model[0] == '\0' )
        return;
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index < 0 || (std::size_t) index >= all.size() )
        return;
    atui::net::selectModel( all[index], std::string( model ) );
    atui::settings::saveAll();
}

extern "C" int pmProvRefresh( int index, const char *url, const char *key,
                              const char *modelWant, char *err, int errLen )
{
    std::string u( url != 0 ? url : "" );
    while( !u.empty()
           && ( u[u.size()-1] == ' ' || u[u.size()-1] == '\r'
                || u[u.size()-1] == '\n' ) )
        core::eraseFrom( u, u.size() - 1 );
    const std::string k( key != 0 ? key : "" );
    std::vector<std::string> ids;
    std::string why;
    bool fetched = false;
#ifdef ATUI_HAVE_NETWORK
    fetched = atui::net::fetchModels( u, k, ids, why );
#endif
    if( !fetched )
    {
        if( err != 0 && errLen > 0 )
        {
#ifdef ATUI_HAVE_NETWORK
            const std::string m = "Refresh failed: " + why;
#else
            const std::string m = "Model list needs a network build.";
#endif
            copyField_( m, err, (std::size_t) errLen );
        }
        return -1;
    }
    std::vector<atui::net::ProviderSettings> &all = atui::net::providers();
    if( index >= 0 && (std::size_t) index < all.size() )
    {
        atui::net::ProviderSettings &p = all[index];
        const std::string want( modelWant != 0 ? modelWant : "" );
        if( !want.empty() )
            p.model = want;             // keep what the field says
        atui::net::setModels( p, ids );
    }
    return (int) ids.size();
}


void TApp::showTheme()
{
    // A windowed front shows PM's radio buttons instead (pmdlg.cpp); the
    // tvision picker below stays as the consoles' own.
    if( gPmDialogs && gPmDialogs->theme && gPmDialogs->theme() )
        return;

    // Radio-button picker (tvdemo mousedlg.cpp pattern). Index order matches
    // the TSItem list below: 0 = classic, 1 = dark.
    TDialog *d = new TDialog( TRect( 0, 0, 34, 11 ), "Options - Theme" );
    d->options |= ofCentered;

    d->insert( new TStaticText( TRect( 3, 1, d->size.x - 2, 2 ),
        "Color theme:" ) );

    TRadioButtons *pick = new TRadioButtons(
        TRect( 5, 3, d->size.x - 3, 5 ),
        new TSItem( "~C~lassic",
        new TSItem( "~D~ark", NULL ) ) );
    d->insert( pick );

    ushort sel = ( currentTheme() == ThemeClassic ) ? 0 : 1;
    pick->setData( &sel );

    TButton *ok     = new TButton( TRect( 5,  7, 15, 9 ), "O~K~",
                                   cmOK, bfDefault );
    TButton *cancel = new TButton( TRect( 17, 7, 27, 9 ), "Cancel",
                                   cmCancel, bfNormal );
    d->insert( ok );
    d->insert( cancel );

    if( execDialog_( d ) == cmOK )
    {
        ushort chosen = 0;
        pick->getData( &chosen );
        if( setTheme( chosen == 0 ? ThemeClassic : ThemeDark ) )
            setScreenMode( TScreen::screenMode );
        atui::settings::saveAll();
    }
    destroy( d );
}

// Options > Settings: the numeric preferences, each a plain number field.
//
// Typed rather than picked from a list: what counts as a comfortable wheel step,
// or a patient enough wait, depends on the mouse and the model, and neither fits
// a fixed set of choices. Each field prints the range it accepts, because there
// is nothing left to click for a hint.
class SettingsDialog : public TDialog
{
public:
    // Zeroed in the constructor: `= 0` on a member is C++11.
    TInputLine    *wheel;
    TInputLine    *timeout;
    TRadioButtons *modes;
    TInputLine    *judgeModel;
    TInputLine    *judgeSeconds;
    TInputLine    *cmdTimeout;

    SettingsDialog();

    // The number in `line`, or `keep` when it holds none: clearing a field is
    // not a change, and 0 is outside every range here.
    static int numberIn( TInputLine *line, int keep );

    // Same, for a number a 16-bit `int` cannot hold: the command timeout is
    // allowed up to a day's worth of seconds. Here 0 *is* a value, and it is the
    // only way to say "no limit"; it is the empty field that means "unchanged".
    static long longIn( TInputLine *line, long keep );
};

SettingsDialog::SettingsDialog()
    : TWindowInit( &TDialog::initFrame ),
      TDialog( TRect( 0, 0, 66, 25 ), "Options - Settings" ),
      wheel( 0 ), timeout( 0 ), modes( 0 ), judgeModel( 0 ), judgeSeconds( 0 ),
      cmdTimeout( 0 )
{
    options |= ofCentered;

    char range[ 32 ];

    // Digits a field can hold. A TInputLine's limit counts the terminating NUL
    // and the widget spends its first and last column on scroll arrows, so n
    // digits need a limit of n + 1 and a field n + 2 columns wide: ask for 4 in
    // a 5 column field and the fourth keystroke is silently thrown away. Five
    // covers the widest value here (1440 minutes) with a digit to spare.
    const int kDigits = 5;
    const short fieldLeft = 31, noteLeft = fieldLeft + kDigits + 3;

    insert( new TStaticText( TRect( 3, 2, 30, 3 ),
                             "Mouse wheel, lines/notch:" ) );
    wheel = new TInputLine( TRect( fieldLeft, 2,
                                   fieldLeft + kDigits + 2, 3 ), kDigits + 1 );
    insert( wheel );
    std::snprintf( range, sizeof range, "%d to %d",
              atui::settings::kMinWheelLines, atui::settings::kMaxWheelLines );
    insert( new TStaticText( TRect( noteLeft, 2, size.x - 3, 3 ), range ) );

    insert( new TStaticText( TRect( 3, 4, 30, 5 ),
                             "Request timeout, minutes:" ) );
    timeout = new TInputLine( TRect( fieldLeft, 4,
                                     fieldLeft + kDigits + 2, 5 ), kDigits + 1 );
    insert( timeout );
    std::snprintf( range, sizeof range, "%d to %d",
              atui::net::kMinRequestMinutes, atui::net::kMaxRequestMinutes );
    insert( new TStaticText( TRect( noteLeft, 4, size.x - 3, 5 ), range ) );

    // Permissions: an enum is meant for radio buttons - the three modes are
    // choices, not numbers, and the parenthesised name is what goes in the
    // config file and in permissions.log, so the wording here can be revised
    // without the user losing the thread.
    insert( new TStaticText( TRect( 3, 6, size.x - 3, 7 ),
                             "Before running something:" ) );
    // The third choice is a second model call, so it is only offered by a build
    // that can make one.  A dialog that listed it without a transport would be
    // advertising a way of deciding that never decides -- and the mode would then
    // be saved into the config file, where it outlives the argument for it.
    TSItem *agentItem = atui::tools::agentModeAvailable()
        ? new TSItem( "A model judges what the facts cannot settle (agent)",
                      NULL )
        : NULL;
    modes = new TRadioButtons(
        TRect( 5, 7, size.x - 4, 10 ),
        new TSItem( "Always ask before a tool runs (ask_all)",
        new TSItem( "In-project work is fine, ask outside (exact)",
                    agentItem ) ) );
    insert( modes );
    ushort chosen = ( atui::tools::permissionMode() ==
                      atui::tools::pmExact ) ? 1
                    : ( atui::tools::permissionMode() ==
                        atui::tools::pmAgent ) ? 2 : 0;
    modes->setData( &chosen );

    if( atui::tools::agentModeAvailable() )
    {
        insert( new TStaticText( TRect( 3, 11, 30, 12 ),
                                 "Judging model:" ) );
        judgeModel = new TInputLine( TRect( fieldLeft, 11,
                                            (short) ( fieldLeft + 26 ), 12 ), 40 );
        insert( judgeModel );

        insert( new TStaticText( TRect( 3, 12, 30, 13 ),
                                 "Judging seconds:" ) );
        judgeSeconds = new TInputLine( TRect( fieldLeft, 12,
                                              fieldLeft + 4, 13 ), 3 );
        insert( judgeSeconds );
        std::snprintf( range, sizeof range, "%d to %d",
                  atui::tools::kMinJudgeSeconds, atui::tools::kMaxJudgeSeconds );
        insert( new TStaticText( TRect( fieldLeft + 6, 12, size.x - 3, 13 ),
                                 range ) );
    }
    else
    {
        // Two fields that would configure a model this build cannot reach, and in
        // their place the reason.  Empty space would read as a bug, and a
        // greyed-out field as a promise.
        insert( new TStaticText( TRect( 3, 11, size.x - 3, 13 ),
            "Judging is done by a second model, which needs a\n"
            "build with a network transport. This one asks." ) );
    }

    // `[tools] command_timeout`, and deliberately the only one of the two command
    // settings that is here. `pass_env` - the names to hand a command anyway -
    // stays in the config file on purpose: it is the setting whose whole job is to
    // let one credential-shaped variable through, and a dialog that makes it as
    // easy to type as the wheel speed is a dialog that gets typed in.
    insert( new TStaticText( TRect( 3, 13, 30, 14 ),
                             "Command timeout, sec:" ) );
    cmdTimeout = new TInputLine( TRect( fieldLeft, 13,
                                        fieldLeft + kDigits + 2, 14 ), kDigits + 1 );
    insert( cmdTimeout );
    std::snprintf( range, sizeof range, "%ld to %ld, 0 = none",
              atui::tools::kMinCommandTimeout, atui::tools::kMaxCommandTimeout );
    insert( new TStaticText( TRect( noteLeft, 13, size.x - 3, 14 ), range ) );

    setInput_( wheel, atui::core::toString( atui::settings::wheelLines() ) );
    setInput_( timeout, atui::core::toString( atui::net::requestMinutes() ) );
    if( judgeModel )
        setInput_( judgeModel, atui::tools::judgeModelOverride() );
    if( judgeSeconds )
        setInput_( judgeSeconds, atui::core::toString( atui::tools::judgeSeconds() ) );
    setInput_( cmdTimeout, atui::core::toString( atui::tools::commandTimeoutSeconds() ) );

    // TStaticText wraps at the width it was given and then clips to the height it
    // was given, silently both times - so a paragraph is measured in rows of the
    // box, not in sentences. The About box lost two lines that way, which is why
    // every row here is counted against the box it sits in and the dialog is 25
    // rows tall because DOS text mode is, and 25 rows is the whole screen.
    // One line or the other about judging, and both are the same length so the
    // paragraph below stays the same shape on screen.
    const char *judgeHelp = atui::tools::agentModeAvailable()
        ? "Judging is by a second model; blank uses the chat model."
        : "Nothing is judged here: no model can be reached.";
    insert( new TStaticText( TRect( 3, 15, size.x - 3, 22 ),
        ( std::string(
        "One wheel notch scrolls the chat by that many lines; the\n"
        "request timeout is per request, so a tool round gets it\n"
        "again. A command is stopped at its timeout along with\n"
        "everything it started, and 0 there means no limit. A\n"
        "field with no number in it keeps the value it has.\n"
        "\n" ) + judgeHelp ).c_str() ) );

    TButton *ok     = new TButton( TRect( 19, 22, 31, 24 ), "~O~K",
                                   cmOK, bfDefault );
    TButton *cancel = new TButton( TRect( 33, 22, 47, 24 ), "Cancel",
                                   cmCancel, bfNormal );
    insert( ok );
    insert( cancel );
}

int SettingsDialog::numberIn( TInputLine *line, int keep )
{
    const std::string text( line->data );
    const size_t digits = text.find_first_of( "0123456789" );
    if( digits == std::string::npos ) return keep;
    return std::atoi( text.c_str() + digits );
}

long SettingsDialog::longIn( TInputLine *line, long keep )
{
    const std::string text( line->data );
    const size_t digits = text.find_first_of( "0123456789" );
    if( digits == std::string::npos ) return keep;
    return std::atol( text.c_str() + digits );
}

// Each field is clamped into the range it prints, so an entry of 99999 becomes
// the largest accepted value rather than silently meaning something else.
void TApp::showSettings()
{
    // A windowed front with the native form shows that instead; the OK
    // path ran whole inside the seam it called (pmSettingsApply).
    if( gPmDialogs && gPmDialogs->settings && gPmDialogs->settings() )
        return;

    SettingsDialog *d = new SettingsDialog;
    if( execDialog_( d ) == cmOK )
    {
        atui::settings::wheelLines() = atui::settings::clampWheelLines(
            SettingsDialog::numberIn( d->wheel, atui::settings::wheelLines() ) );
        atui::net::requestMinutes() = atui::net::clampRequestMinutes(
            SettingsDialog::numberIn( d->timeout, atui::net::requestMinutes() ) );

        // Permissions. Changing the mode takes effect on the next tool call;
        // nothing cached has to be thrown away, because a judgement is keyed on
        // the model and the project as well as the command.
        ushort chosen = 0;
        d->modes->getData( &chosen );
        atui::tools::permissionMode() =
            ( chosen == 1 ) ? atui::tools::pmExact
                            : ( chosen == 2 ) ? atui::tools::pmAgent
                                              : atui::tools::pmAskAll;

        // The judging fields are absent in a build that cannot reach a model, and
        // absent fields change nothing -- in particular they do not clear a value
        // written by a build that can.
        if( d->judgeModel && d->judgeSeconds )
        {
            std::string model( d->judgeModel->data );
            const size_t from = model.find_first_not_of( " \t" );
            const size_t to   = model.find_last_not_of( " \t" );
            atui::tools::judgeModelOverride() =
                ( from == std::string::npos ) ? std::string()
                                              : model.substr( from, to - from + 1 );

            atui::tools::judgeSeconds() = atui::tools::clampJudgeSeconds(
                SettingsDialog::numberIn( d->judgeSeconds,
                                          atui::tools::judgeSeconds() ) );
        }

        // Unlike the other fields, 0 in this one is an answer: no limit. Only a
        // field with no digits in it at all means "leave it alone".
        atui::tools::commandTimeoutSeconds() = atui::tools::clampCommandTimeout(
            SettingsDialog::longIn( d->cmdTimeout,
                                    atui::tools::commandTimeoutSeconds() ) );
        updatePermissionStatus_();

        atui::settings::saveAll();
    }
    destroy( d );
}

// Options > Prompts: the words the model reads before every answer.
//
// The brief gets a checkbox because it is written for the machine,
// not for the user -- what it deserves is a veto, not a red pen. The
// instructions get a file and the machine's own editor, because six
// dialog fields were never going to hold what a person wants to say
// to a model: the dialog shows where the file is, how full it is,
// and the first lines of it, and Edit hands the rest to $EDITOR on
// unix, e.exe on OS/2, notepad.exe on Windows. The file is the
// store -- OK applies the checkbox, never the lines -- so an editor
// open alongside this dialog races nothing.
class PromptsDialog : public TDialog
{
public:
    TCheckBoxes   *briefBox;
    TStaticText   *fileLine;
    TStaticText   *countLine;
    TStaticText   *preview;
    TStaticText   *status;
    std::string    path;

    PromptsDialog();

    void handleEvent( TEvent &event );

    // Read the file and update count and preview from it.
    void refresh();
    void setStatus_( const std::string &text );

private:
    // TStaticText is read-only by design, so refreshing one means
    // replacing it. Statics take no focus and own no state, which is
    // exactly what makes the swap safe from inside a button's event.
    void setStatic_( TStaticText *&slot, const TRect &bounds,
                     const std::string &text );
};

PromptsDialog::PromptsDialog()
    : TWindowInit( &TDialog::initFrame ),
      TDialog( TRect( 0, 0, 76, 19 ), "Options - Prompts" ),
      briefBox( 0 ), fileLine( 0 ), countLine( 0 ), preview( 0 ),
      status( 0 )
{
    options |= ofCentered;
    path = atui::settings::promptsFilePath();

    insert( new TStaticText( TRect( 3, 1, 73, 3 ),
        "The system message the model reads before every\n"
        "answer: this machine's description, and your words." ) );

    briefBox = new TCheckBoxes(
        TRect( 4, 4, 72, 5 ),
        new TSItem( "Include the host brief (what this machine is)",
                    NULL ) );
    insert( briefBox );
    ushort bits = atui::core::agentPrompts().hostBrief ? 0x1 : 0;
    briefBox->setData( &bits );

    fileLine   = new TStaticText( TRect( 3, 6,  73, 7 ), "" );
    countLine  = new TStaticText( TRect( 3, 7,  73, 8 ), "" );
    preview    = new TStaticText( TRect( 5, 8,  73, 11 ), "" );
    status     = new TStaticText( TRect( 3, 12, 73, 13 ), "" );
    insert( fileLine );
    insert( countLine );
    insert( preview );
    insert( status );
    refresh();

    insert( new TButton( TRect( 3, 15, 24, 17 ), "~E~dit in editor...",
                         CmdPromptEdit, bfNormal ) );
    insert( new TButton( TRect( 27, 15, 40, 17 ), "~R~eload",
                         CmdPromptReload, bfNormal ) );
    insert( new TButton( TRect( 43, 15, 55, 17 ), "~O~K",
                         cmOK, bfDefault ) );
    insert( new TButton( TRect( 58, 15, 71, 17 ), "Cancel",
                         cmCancel, bfNormal ) );
}

void PromptsDialog::setStatic_( TStaticText *&slot, const TRect &bounds,
                                const std::string &text )
{
    if( slot )
    {
        remove( slot );
        delete slot;
    }
    slot = new TStaticText( bounds, text.c_str() );
    insert( slot );
}

void PromptsDialog::refresh()
{
    std::string err;
    atui::core::loadPromptsFile( path, err );   // keeps old lines on failure

    setStatic_( fileLine, TRect( 3, 6, 73, 7 ),
                "Instructions file: " + path );
    const std::vector<std::string> &lines = atui::core::agentPrompts().extra;
    setStatic_( countLine, TRect( 3, 7, 73, 8 ),
                atui::core::toString( (long)lines.size() ) + " lines. Editor: "
                + atui::core::promptsEditor()
                + ( lines.empty() ? "  (Edit creates the file)" : "" ) );

    std::string view;
    for( std::size_t i = 0; i != lines.size() && i != 3; ++i )
    {
        if( !view.empty() )
            view += "\n";
        view += "| " + atui::core::fitPreviewLine( lines[ i ], 68 );
    }
    if( view.empty() )
        view = "| (empty -- nothing extra rides the request)";
    setStatic_( preview, TRect( 5, 8, 73, 11 ), view );
}

void PromptsDialog::setStatus_( const std::string &text )
{
    setStatic_( status, TRect( 3, 12, 73, 13 ), text );
    drawView();
}

void PromptsDialog::handleEvent( TEvent &event )
{
    if( event.what == evCommand )
    {
        if( event.message.command == CmdPromptEdit )
        {
            std::string err;
            if( atui::core::openPromptsEditor( path, err ) )
            {
                // Unix editors scribble over the whole screen and
                // arrive back with their work done; PM editors
                // arrive with their window and their work still
                // ahead, and Reload is the user saying when.
                repaintScreen_();
                refresh();
                setStatus_( "File saved by the editor." );
            }
            else
                setStatus_( err );
            clearEvent( event );
            return;
        }
        if( event.message.command == CmdPromptReload )
        {
            std::string err;
            if( atui::core::loadPromptsFile( path, err ) )
                setStatus_( "Reloaded from the file." );
            else
                setStatus_( err );
            refresh();
            clearEvent( event );
            return;
        }
    }
    TDialog::handleEvent( event );
}

void TApp::showPrompts()
{
    // The windowed front shows its native twin when the kit has one.
    if( gPmDialogs && gPmDialogs->prompts && gPmDialogs->prompts() )
        return;

    PromptsDialog *d = new PromptsDialog;
    if( execDialog_( d ) == cmOK )
    {
        // OK means the checkbox; the instruction lines are whatever
        // the file holds, and the file answers only to its editor.
        ushort bits = 0;
        d->briefBox->getData( &bits );
        atui::core::agentPrompts().hostBrief = ( bits & 0x1 ) != 0;
        atui::settings::saveAll();
    }
    destroy( d );
}

/* The settings form's data path for a native PM twin (pmdialogs.h).
   The dialog owns the tvision numberIn quirk -- an entry with no
   digits in it means "unchanged", and it answers by handing back the
   snapshot value it was given -- so what arrives here is always a
   number and the work is exactly the tvision OK path: clamp, assign,
   map the radio, and skip the judging fields when there is no agent.
   Note 0 in commandTimeout is still a real answer ("no limit"); only
   digits decide, and the dialog kept the snapshot when there were
   none.  The status line and the save finish the path, as the tvision
   OK button did. */
extern "C" void pmSettingsSnapshot( PmSettings *out )
{
    if( out == 0 )
        return;
    out->wheelLines = atui::settings::wheelLines();
    out->wheelMin = atui::settings::kMinWheelLines;
    out->wheelMax = atui::settings::kMaxWheelLines;
    out->requestMinutes = atui::net::requestMinutes();
    out->requestMin = atui::net::kMinRequestMinutes;
    out->requestMax = atui::net::kMaxRequestMinutes;
    out->permissionMode = (int) atui::tools::permissionMode();
    out->agentAvailable = atui::tools::agentModeAvailable() ? 1 : 0;
    out->judgeSeconds = atui::tools::judgeSeconds();
    out->judgeMin = atui::tools::kMinJudgeSeconds;
    out->judgeMax = atui::tools::kMaxJudgeSeconds;
    copyField_( atui::tools::judgeModelOverride(), out->judgeModel,
                sizeof( out->judgeModel ) );
    out->commandTimeout = atui::tools::commandTimeoutSeconds();
    out->commandMin = atui::tools::kMinCommandTimeout;
    out->commandMax = atui::tools::kMaxCommandTimeout;
    out->promptLines = atui::settings::promptLines();
    out->promptMin = atui::settings::kMinPromptLines;
    out->promptMax = atui::settings::kMaxPromptLines;
}

extern "C" void pmSettingsApply( const PmSettings *in )
{
    if( in == 0 )
        return;
    atui::settings::wheelLines() =
        atui::settings::clampWheelLines( in->wheelLines );
    atui::net::requestMinutes() =
        atui::net::clampRequestMinutes( in->requestMinutes );
    atui::tools::permissionMode() =
        ( in->permissionMode == 1 )
            ? atui::tools::pmExact
            : ( in->permissionMode == 2 )
                  ? atui::tools::pmAgent
                  : atui::tools::pmAskAll;
    if( in->agentAvailable )
    {
        const std::string model( in->judgeModel );
        const size_t from = model.find_first_not_of( " \t" );
        const size_t to   = model.find_last_not_of( " \t" );
        atui::tools::judgeModelOverride() =
            ( from == std::string::npos )
                ? std::string()
                : model.substr( from, to - from + 1 );
        atui::tools::judgeSeconds() = atui::tools::clampJudgeSeconds(
            in->judgeSeconds );
    }
    atui::tools::commandTimeoutSeconds() =
        atui::tools::clampCommandTimeout( in->commandTimeout );
    atui::settings::promptLines() =
        atui::settings::clampPromptLines( in->promptLines );
    updatePermissionStatus_();
    atui::settings::saveAll();
}

/* The prompts form's data path for a native PM twin (pmdialogs.h).
   The view reads the prompt file fresh every time -- that is what
   makes the Reload button honest while e.exe still holds the window
   open -- and OK is just the checkbox, because the file, not the
   dialog, owns the instruction lines. */
extern "C" void pmPromptsView( PmPromptsView *out )
{
    if( out == 0 )
        return;
    const std::string path = atui::settings::promptsFilePath();
    std::string err;
    atui::core::loadPromptsFile( path, err );    // keeps old lines on failure
    const atui::core::AgentPrompts &p = atui::core::agentPrompts();
    out->hostBrief = p.hostBrief ? 1 : 0;
    out->lineCount = (int)p.extra.size();
    copyField_( path, out->filePath, sizeof( out->filePath ) );
    for( int i = 0; i < 3; ++i )
    {
        out->preview[ i ][ 0 ] = '\0';
        if( (std::size_t) i < p.extra.size() )
            copyField_( atui::core::fitPreviewLine( p.extra[ i ], 119 ),
                        out->preview[ i ], sizeof( out->preview[ i ] ) );
    }
    copyField_( atui::core::promptsEditor(), out->editorName,
                sizeof( out->editorName ) );
}

extern "C" void pmPromptsEdit( void )
{
    std::string err;
    atui::core::openPromptsEditor( atui::settings::promptsFilePath(), err );
}

extern "C" void pmPromptsOk( int hostBrief )
{
    atui::core::agentPrompts().hostBrief = hostBrief != 0;
    atui::settings::saveAll();
}

// The PM driver's one-way question during growth: how tall may the prompt
// strip get. Read on every resize, so a change in Options lands with the
// next reflow; the driver clamps again because it will not trust a number
// it did not measure. (Named and linked exactly like the transcript pair.)
extern "C" int pmKitPromptLines( void )
{
    return atui::settings::promptLines();
}

// The palette attribute (BIOS fg|bg nibbles) the current theme gives
// normal window text -- the native chrome's two colors come from this one
// number, so the prompt and the status band move with the theme.  It is
// theme.cpp's own mapping for a plain window line (classic 0x07, black on
// the white background; dark 0x87, light gray on dark gray, the dark
// theme's stated remap of exactly that byte); the driver turns the nibbles
// into RGB and asks nothing else of palette semantics.
extern "C" int pmKitWindowAttr( void )
{
    return currentTheme() == ThemeDark ? 0x87 : 0x07;
}

// The driver calls this once, right after installing the kit: the
// application object (and with it the desktop's one status push) is
// constructed before the screen exists, so that first push had no window
// to talk to and the band kept its birth word.  Here there is a window,
// and the provider, mode and hint go down at last.
extern "C" void pmKitStatusRefresh( void )
{
    updateProviderStatus_();
}

// --- undo a file change --------------------------------------------------------
//
// core/journal.h keeps a copy of every file atui is about to change; this is the
// only way to look at them from inside the program. It is deliberately a plain
// list with two actions. An undo that tried to merge changes, or that picked on
// its own which of several edits to roll back, would be a worse thing to trust
// with a file the user is working on than nine rows and a "Restore" button.
//
// What is listed is exactly what the journal directory contains, so the box and
// `type U000123.INF` on a machine with no tooling say the same thing.
//
// Commands of the undo dialog's own: a subclassed TDialog that intercepts them
// before TDialog sees them, which is how the provider dialog's buttons work.
enum { CmdUndoRestore = 2020, CmdUndoDiscard = 2021 };

// Nine rows is the most that fits a 25-row terminal with the header, the status
// line and the buttons, and single-digit numbering sorts correctly in the list
// box's collection (which sorts its items, so row order is label order).
const int kUndoRows = 9;

// "2026-10-13T09:14:02Z" -> "10-13 09:14". The year is left out of a list where
// every entry is from this one; the dialogs spell it out in full.
static std::string undoClock_( const std::string &stamp )
{
    if( stamp.size() < 16 ) return stamp;
    return stamp.substr( 5, 5 ) + " " + stamp.substr( 11, 5 );
}

// The target as the user would name it: relative to the project when it is in
// the project, absolute otherwise (a path that left the tree should not be
// printed as if it had not).
static std::string undoPath_( const std::string &target )
{
    const std::string root = atui::tools::projectRoot();
    if( !root.empty() && atui::core::startsWith( target, root.c_str() ) )
    {
        std::string rest = target.substr( root.size() );
        if( rest.size() > 1 && ( rest[0] == '/' || rest[0] == '\\' ) )
            return rest.substr( 1 );
        if( rest.size() == 1 && ( rest[0] == '/' || rest[0] == '\\' ) )
            return std::string( "." );
    }
    return target;
}

static std::string undoRowLabel_( const atui::core::journal::Entry &e, int ordinal )
{
    atui::core::Fmt s;
    s << ( ordinal + 1 ) << ". " << undoPath_( e.target )
      << "   " << undoClock_( e.stamp )
      << "  " << atui::core::journal::humanBytes( e.bytes );
    // An interrupted write goes first and says so: it is the entry that may be
    // the only copy of a file, and a list that buried it under newer edits would
    // be a list that hid the one thing worth acting on.
    if( e.pending ) s << "  INTERRUPTED";
    return s.str();
}

// A centred modal box with wrapped text and one to three buttons.
//
// Not stock messageBox(): that is sized for about three lines and clips the
// rest, which here would cut off the path or the rule the box exists to show.
// Buttons are given in display order, laid out from the right, and the LAST one
// is the default - TVision focuses the view inserted last, and a focused
// TButton makes itself the default, so the declining button goes last and Enter
// and Esc both do the safe thing.
ushort showModalBox_( const std::string &title, const std::string &body,
                      const char *labelA, ushort cmdA,
                      const char *labelB, ushort cmdB,
                      const char *labelC, ushort cmdC )
{
    struct Btn { const char *label; ushort cmd; };
    const Btn in[3] = { { labelA, cmdA }, { labelB, cmdB }, { labelC, cmdC } };
    int n = 0;
    for( int i = 0; i < 3; ++i )
        if( in[i].label ) n = i + 1;
    if( n == 0 ) return cmCancel;

    const short deskW = TProgram::deskTop ? TProgram::deskTop->size.x : 80;
    const short deskH = TProgram::deskTop ? TProgram::deskTop->size.y : 25;
    short textW = 60;
    if( textW > deskW - 10 ) textW = (short) ( deskW - 10 );
    if( textW < 24 ) textW = 24;

    std::vector<std::string> rows = wrapText_( body, textW );
    short maxRows = (short) ( deskH - 8 );
    if( maxRows < 1 ) maxRows = 1;
    if( (short) rows.size() > maxRows )
    {
        rows.resize( maxRows );
        rows.back() += "...";
    }

    std::string text;
    for( size_t i = 0; i < rows.size(); ++i )
    {
        if( i != 0 ) text += "\n";
        text += rows[i];
    }

    const short w = (short) ( textW + 6 );
    const short h = (short) ( (short) rows.size() + 5 );
    TDialog *d = new TDialog( TRect( 0, 0, w, h ), title.c_str() );
    d->options |= ofCentered;
    d->insert( new TStaticText( TRect( 3, 1, (short) ( w - 2 ), (short) ( h - 4 ) ),
                                text.c_str() ) );

    const short group = (short) ( n * 12 + ( n - 1 ) );
    short x = (short) ( w - 4 - group );
    if( x < 2 ) x = 2;
    for( int i = 0; i < n; ++i )
    {
        const bool last = ( i == n - 1 );
        d->insert( new TButton( TRect( x, (short) ( h - 3 ), (short) ( x + 12 ),
                                       (short) ( h - 1 ) ),
                                in[i].label, in[i].cmd,
                                last ? bfDefault : bfNormal ) );
        x = (short) ( x + 13 );
    }

    const ushort r = execDialog_( d );
    TObject::destroy( d );
    return r;
}

// A question about a file, with No as the default.
static bool askYesNo_( const std::string &title, const std::string &body )
{
    return showModalBox_( title, body, "~Y~es", cmYes, "~N~o", cmNo, 0, 0 ) == cmYes;
}

// Something that happened, that the user should see before continuing.
static void showNote_( const std::string &title, const std::string &body )
{
    showModalBox_( title, body, "OK", cmOK, 0, 0, 0, 0 );
}

// Puts one entry's contents back.
//
// `consented` says a person has already been shown this exact file and said to
// restore it (the start-up recovery dialog). Otherwise the write goes through
// the permission policy like every other write atui makes, so a rule that will
// not let atui touch .env will not let it restore .env either - the fact that a
// menu item was clicked is not a fact about the file.
//
// One exception is made, and it is rung 16: a restore is refused for want of an
// undo copy when the copy in hand IS the undo copy, so that answer is dropped
// rather than repeated back at the user.
enum RestoreResult { urDone = 0, urDeclined, urFailed };

RestoreResult restoreEntry_( const atui::core::journal::Entry &entry,
                             bool consented, std::string &message )
{
    if( !consented )
    {
        const atui::tools::Permission p = atui::tools::decide(
            atui::tools::PermissionSubject( atui::tools::psPath, entry.target ) );
        if( p.outcome != atui::tools::poRun && p.rung != atui::tools::prNoUndoNet )
        {
            atui::core::Fmt q;
            q << "Restore '" << entry.target << "'?\n\n"
              << "It held these bytes on " << entry.stamp << ", and atui's rules "
              << "would not overwrite the file without asking a person:\n\n  "
              << atui::tools::decisionNote( p )
              << "\n\nPut the saved copy back?";
            if( !askYesNo_( "Restore file", q.str() ) )
            {
                message = "you said no";
                return urDeclined;
            }
        }
    }

    std::string err;
    if( !atui::core::journal::restore( entry, err ) )
    {
        message = err;
        return urFailed;
    }
    message = "restored " + undoPath_( entry.target );
    return urDone;
}

class UndoDialog : public TDialog
{
public:
    // Zeroed in the constructor: `= 0` on a member is C++11.
    TListBox      *list;
    TStaticText   *header;
    TStaticText   *status;
    TRect          headerRect;
    TRect          statusRect;
    std::vector<atui::core::journal::Entry> items;

    UndoDialog();
    void loadList();
    void setHeader( const std::string &text );
    void setStatus( const std::string &text );
    void act( bool discardIt );
    virtual void handleEvent( TEvent& event );
};

UndoDialog::UndoDialog()
    : TWindowInit( &TDialog::initFrame ),
      TDialog( TRect( 0, 0, 74, kUndoRows + 10 ), "Undo a file change" ),
      list( 0 ), header( 0 ), status( 0 )
{
    options |= ofCentered;

    // Two rows: the header names the journal directory, and directory paths are
    // longer than one row. TStaticText clips what does not fit rather than
    // wrapping, so the space has to be given up front.
    headerRect  = TRect( 3, 1, size.x - 3, 3 );
    const short listTop = 4;

    TScrollBar *sb = new TScrollBar( TRect( size.x - 4, listTop, size.x - 3,
                                            (short) ( listTop + kUndoRows - 1 ) ) );
    insert( sb );
    // Single click picks a row (the same ModelListBox the provider dialog uses):
    // the stock list box wants a double click, which is a poor thing to make
    // somebody do to a file they are about to overwrite.
    list = new ModelListBox( TRect( 3, listTop, (short) ( size.x - 5 ),
                                    (short) ( listTop + kUndoRows - 1 ) ), 1, sb );
    list->newList( new TStringCollection( 4096, 32 ) );
    insert( list );

    statusRect = TRect( 3, (short) ( listTop + kUndoRows ), size.x - 3,
                        (short) ( listTop + kUndoRows + 1 ) );
    setStatus( "Restore puts a saved copy back; Discard throws it away." );

    insert( new TButton( TRect( 3, size.y - 4, 17, size.y - 2 ),
                         "~R~estore", CmdUndoRestore, bfNormal ) );
    insert( new TButton( TRect( 19, size.y - 4, 33, size.y - 2 ),
                         "~D~iscard", CmdUndoDiscard, bfNormal ) );
    insert( new TButton( TRect( size.x - 16, size.y - 4, size.x - 3, size.y - 2 ),
                         "Cancel", cmCancel, bfDefault ) );

    loadList();
}

// Rebuilds the rows. Interrupted writes lead, then everything else newest first
// (which is what the journal already gives), capped at what fits on screen.
void UndoDialog::loadList()
{
    core::clearAll( items );
    atui::core::journal::entries( items );

    std::vector<atui::core::journal::Entry> ordered;
    for( std::size_t i = 0; i < items.size(); ++i )
        if( items[i].pending ) ordered.push_back( items[i] );
    for( std::size_t i = 0; i < items.size(); ++i )
        if( !items[i].pending ) ordered.push_back( items[i] );
    items.swap( ordered );

    TStringCollection *coll = new TStringCollection( 4096, 32 );
    const std::size_t shown = items.size() < (std::size_t) kUndoRows
                            ? items.size() : (std::size_t) kUndoRows;
    for( std::size_t i = 0; i < shown; ++i )
        coll->insert( dupStr_( undoRowLabel_( items[i], (int) i ) ) );
    list->newList( coll );

    atui::core::Fmt h;
    if( !atui::core::journal::enabled() )
        h << "The undo journal is switched off ([undo] enabled), so atui holds "
             "no copies of anything.";
    else
    {
        h << atui::core::journal::describe();
        // Nothing is hidden by this box, only fitted to it: the older entries are
        // still in the journal, and the header names the directory so they can be
        // read with any pager.
        if( shown < items.size() ) h << " - showing the newest " << shown;
    }
    setHeader( h.str() );
}

void UndoDialog::setHeader( const std::string &text )
{
    if( header ) { destroy( header ); header = 0; }
    header = new TStaticText( headerRect, text.c_str() );
    insert( header );
    header->drawView();
}

void UndoDialog::setStatus( const std::string &text )
{
    if( status ) { destroy( status ); status = 0; }
    status = new TStaticText( statusRect, text.c_str() );
    insert( status );
    status->drawView();
}

// Acts on the selected row. The row's leading number is what identifies the
// entry - the collection sorts its items, so a row position is not an index into
// `items`, and re-reading the label is how the provider dialog maps them back.
void UndoDialog::act( bool discardIt )
{
    // `focused` is the row the list box is on: TListViewer has no accessor, and
    // the ModelListBox above relies on the same member.
    const std::string row = listRow_( list, list->focused );
    if( row.empty() )
    {
        setStatus( "Pick a row first." );
        return;
    }
    size_t pos = 0;
    while( pos < row.size() && row[pos] >= '0' && row[pos] <= '9' ) ++pos;
    if( pos == 0 )
    {
        setStatus( "Pick a row first." );
        return;
    }
    const int which = std::atoi( row.substr( 0, pos ).c_str() ) - 1;
    if( which < 0 || (std::size_t) which >= items.size() )
    {
        setStatus( "That row is out of date; the list has been refreshed." );
        loadList();
        return;
    }

    const atui::core::journal::Entry entry = items[which];

    if( discardIt )
    {
        // Discarding is the one action here that cannot be undone: it destroys
        // the only copy of what the file used to hold.
        atui::core::Fmt q;
        q << "Throw away the saved copy of\n\n  " << undoPath_( entry.target )
          << "\n\nfrom " << entry.stamp << "? Nothing else holds what was in that "
          "file before atui changed it.";
        if( !askYesNo_( "Discard saved copy", q.str() ) ) return;

        std::string err;
        if( !atui::core::journal::discard( entry, err ) )
            setStatus( "Not discarded: " + err );
        else
            setStatus( "Discarded the copy of " + undoPath_( entry.target ) );
        loadList();
        return;
    }

    std::string message;
    const RestoreResult r = restoreEntry_( entry, false, message );
    // The transcript records what happened to a file, not what didn't: a declination
    // is already on screen in the dialog.
    if( g_transcript_ && r != urDeclined ) g_transcript_->appendStatus( message );
    // Named, not passed inline: Borland 5.02 will not bind the const reference
    // setStatus takes to the result of a conditional expression ("Reference
    // initialized with 'std::basic_string<...>', needs lvalue of type the same"),
    // and the same is true of every call in this file that hands a conditional
    // holding two strings to a function.  The name is the fix; the conditional
    // means the same thing on every compiler.
    const std::string status = r == urDone ? message : "Not restored: " + message;
    setStatus( status );
    loadList();
}

void UndoDialog::handleEvent( TEvent& event )
{
    if( event.what == evCommand )
    {
        if( event.message.command == CmdUndoRestore )
        {
            act( false );
            clearEvent( event );
            return;
        }
        if( event.message.command == CmdUndoDiscard )
        {
            act( true );
            clearEvent( event );
            return;
        }
    }
    TDialog::handleEvent( event );   // Cancel closes the box
}

void showUndoDialog_()
{
    // A windowed front with the native list shows that instead.
    if( gPmDialogs && gPmDialogs->undo && gPmDialogs->undo() )
        return;

    UndoDialog *d = new UndoDialog();
    execDialog_( d );
    TObject::destroy( d );
    focusInput_();
}

/* The undo list's data path for a native PM twin (pmdialogs.h).  The
   snapshot -- newest first, interrupted entries moved to the front,
   the tvision dialog's ordering -- belongs to the app, because Entry
   is not a type the dialog may see across the library boundary; its
   rows carry identity the same way tvision's do, as the ordinal that
   opens the label text.  Restore keeps the policy on this side:
   pmUndoNeedsConfirm() asks tools::decide() exactly what
   restoreEntry_ asks before it reaches askYesNo_, and the question
   text is the same -- the native box renders it as a PM question.
   Both actions append to the transcript, as the tvision path did, and
   both leave the snapshot for the caller to rebuild with another
   pmUndoCount(). */
static std::vector<atui::core::journal::Entry> g_undoSnap_;

extern "C" int pmUndoCount( void )
{
    core::clearAll( g_undoSnap_ );
    std::vector<atui::core::journal::Entry> items;
    atui::core::journal::entries( items );
    std::vector<atui::core::journal::Entry> ordered;
    for( std::size_t i = 0; i < items.size(); ++i )
        if( items[i].pending )
            ordered.push_back( items[i] );
    for( std::size_t i = 0; i < items.size(); ++i )
        if( !items[i].pending )
            ordered.push_back( items[i] );
    g_undoSnap_.swap( ordered );
    return (int) g_undoSnap_.size();
}

static const atui::core::journal::Entry *undoAt_( int index )
{
    if( index < 0 || (std::size_t) index >= g_undoSnap_.size() )
        return 0;
    return &g_undoSnap_[index];
}

extern "C" const char *pmUndoLabel( int index )
{
    static std::string s;
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return "";
    s = undoRowLabel_( *e, index );
    return s.c_str();
}

extern "C" const char *pmUndoTarget( int index )
{
    static std::string s;
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return "";
    s = e->target;
    return s.c_str();
}

extern "C" const char *pmUndoStamp( int index )
{
    static std::string s;
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return "";
    s = e->stamp;
    return s.c_str();
}

extern "C" const char *pmUndoHeader( void )
{
    static std::string s;
    if( !atui::core::journal::enabled() )
    {
        s = "The undo journal is switched off ([undo] enabled), so atui "
            "holds no copies of anything.";
        return s.c_str();
    }
    s = atui::core::journal::describe();
    return s.c_str();
}

extern "C" int pmUndoNeedsConfirm( int index )
{
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return 0;
    const atui::tools::Permission p = atui::tools::decide(
        atui::tools::PermissionSubject( atui::tools::psPath, e->target ) );
    return ( p.outcome != atui::tools::poRun
             && p.rung != atui::tools::prNoUndoNet ) ? 1 : 0;
}

extern "C" void pmUndoQuestion( int index, char *buf, int bufLen )
{
    if( buf == 0 || bufLen <= 0 )
        return;
    buf[0] = '\0';
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return;
    const atui::tools::Permission p = atui::tools::decide(
        atui::tools::PermissionSubject( atui::tools::psPath, e->target ) );
    atui::core::Fmt q;
    q << "Restore '" << e->target << "'?\n\nIt held these bytes on "
      << e->stamp << ", and atui's rules would not overwrite the file "
      << "without asking a person:\n\n  " << atui::tools::decisionNote( p )
      << "\n\nPut the saved copy back?";
    copyField_( q.str(), buf, (std::size_t) bufLen );
}

extern "C" void pmUndoRestore( int index, char *msg, int msgLen )
{
    if( msg != 0 && msgLen > 0 )
        msg[0] = '\0';
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return;
    std::string err;
    std::string out;
    if( !atui::core::journal::restore( *e, err ) )
        out = "Not restored: " + err;
    else
        out = "restored " + undoPath_( e->target );
    if( g_transcript_ != 0 )
        g_transcript_->appendStatus( out );
    copyField_( out, msg, (std::size_t) msgLen );
}

extern "C" void pmUndoDiscard( int index, char *msg, int msgLen )
{
    if( msg != 0 && msgLen > 0 )
        msg[0] = '\0';
    const atui::core::journal::Entry *e = undoAt_( index );
    if( e == 0 )
        return;
    std::string err;
    std::string out;
    if( !atui::core::journal::discard( *e, err ) )
        out = "Not discarded: " + err;
    else
        out = "Discarded the copy of " + undoPath_( e->target );
    copyField_( out, msg, (std::size_t) msgLen );
}

/* ---------------------------------------------------------------- sessions -- */

/* Sessions: every conversation this run holds, in one list.  One row
   per session -- ordinal, title, and a marker on the one you are in --
   and the four verbs: New starts one and moves you into it, Rename
   gives the chosen row the title in the entry field, Delete retires
   one (never leaving the app without a conversation), and Switch --
   the default button -- visits the chosen row.  Every verb is refused
   while a reply is in flight, and says so in the status row: the
   answer belongs to the conversation that asked, and arriving in
   another one is the bug this guard prevents. */

const int kSessionRows = 8;

class SessionsDialog : public TDialog
{
public:
    TListBox      *list;
    TInputLine    *title;
    TStaticText   *header;
    TStaticText   *status;
    TRect          headerRect;
    TRect          statusRect;

    SessionsDialog();
    void reload();
    void setHeader_( const std::string &text );
    void setStatus_( const std::string &text );
    long selected_();                       // store index, -1 for none
    virtual void handleEvent( TEvent& event );
};

SessionsDialog::SessionsDialog()
    : TWindowInit( &TDialog::initFrame ),
      TDialog( TRect( 0, 0, 74, kSessionRows + 12 ), "Sessions" ),
      list( 0 ), title( 0 ), header( 0 ), status( 0 )
{
    options |= ofCentered;

    headerRect = TRect( 3, 1, size.x - 3, 3 );
    const short listTop = 4;

    TScrollBar *sb = new TScrollBar( TRect( size.x - 4, listTop, size.x - 3,
                                            (short) ( listTop + kSessionRows - 1 ) ) );
    insert( sb );
    // Single click picks a row (the same ModelListBox the undo list
    // uses): switching is a browse, and a double click makes people
    // click twice where they meant to press Switch.
    list = new ModelListBox( TRect( 3, listTop, (short) ( size.x - 5 ),
                                    (short) ( listTop + kSessionRows - 1 ) ), 1, sb );
    list->newList( new TStringCollection( 4096, 32 ) );
    insert( list );

    statusRect = TRect( 3, (short) ( listTop + kSessionRows ), size.x - 3,
                        (short) ( listTop + kSessionRows + 1 ) );
    setStatus_( "New starts a conversation and moves you into it." );

    insert( new TStaticText( TRect( 3, 14, 8, 14 ), "Title:" ) );
    title = new TInputLine( TRect( 10, 14, size.x - 4, 15 ), 80 );
    insert( title );

    insert( new TButton( TRect( 3, size.y - 4, 15, size.y - 2 ),
                         "~N~ew", CmdSessNew, bfNormal ) );
    insert( new TButton( TRect( 17, size.y - 4, 31, size.y - 2 ),
                         "~R~ename", CmdSessRename, bfNormal ) );
    insert( new TButton( TRect( 33, size.y - 4, 47, size.y - 2 ),
                         "~D~elete", CmdSessDelete, bfNormal ) );
    insert( new TButton( TRect( size.x - 29, size.y - 4, size.x - 17, size.y - 2 ),
                         "~S~witch", cmOK, bfDefault ) );
    insert( new TButton( TRect( size.x - 15, size.y - 4, size.x - 3, size.y - 2 ),
                         "Cancel", cmCancel, bfNormal ) );

    reload();
}

// Rebuilds the rows from the store, and says in the header which one
// is being looked at from the outside.
void SessionsDialog::reload()
{
    TStringCollection *coll = new TStringCollection( 4096, 32 );
    for( std::size_t i = 0; i < g_sessions_.count(); ++i )
        coll->insert( dupStr_( sessionLabel_( i ) ) );
    list->newList( coll );

    atui::core::Fmt h;
    h << "Each session is its own conversation. Current: "
      << g_sessions_.active().title;
    setHeader_( h.str() );
}

void SessionsDialog::setHeader_( const std::string &text )
{
    if( header ) { destroy( header ); header = 0; }
    header = new TStaticText( headerRect, text.c_str() );
    insert( header );
    header->drawView();
}

void SessionsDialog::setStatus_( const std::string &text )
{
    if( status ) { destroy( status ); status = 0; }
    status = new TStaticText( statusRect, text.c_str() );
    insert( status );
    status->drawView();
}

// The chosen row's session: the rows sort, so the row number is
// nothing and the ordinal that opens the label is the identity -- the
// undo list's trick, borrowed with the list box.
long SessionsDialog::selected_()
{
    const std::string row = listRow_( list, list->focused );
    std::size_t pos = 0;
    long which = 0;
    while( pos != row.size() && row[ pos ] >= '0' && row[ pos ] <= '9' )
    {
        which = which * 10 + ( row[ pos ] - '0' );
        ++pos;
    }
    if( pos == 0 )
        return -1;
    --which;                                // rows are numbered from 1
    if( which < 0 || (std::size_t) which >= g_sessions_.count() )
        return -1;
    return which;
}

void SessionsDialog::handleEvent( TEvent &event )
{
    if( event.what == evCommand )
    {
        switch( event.message.command )
        {
        case CmdSessNew:
            {
            const SessionOp op = sessionNew_( std::string( title->data ) );
            setStatus_( op == soOK ? "New session, and you are in it."
                                   : sessionOpMessage_( op ) );
            reload();
            }
            clearEvent( event );
            return;

        case CmdSessRename:
            {
            const long i = selected_();
            if( i < 0 )
                setStatus_( sessionOpMessage_( soNoRow ) );
            else
            {
                const SessionOp op = sessionRename_( (std::size_t) i,
                                                      std::string( title->data ) );
                setStatus_( op == soOK ? "Renamed."
                                       : sessionOpMessage_( op ) );
            }
            reload();
            }
            clearEvent( event );
            return;

        case CmdSessDelete:
            {
            const long i = selected_();
            if( i < 0 )
                setStatus_( sessionOpMessage_( soNoRow ) );
            else
            {
                const SessionOp op = sessionDelete_( (std::size_t) i );
                setStatus_( op == soOK ? "Deleted."
                                       : sessionOpMessage_( op ) );
            }
            reload();
            }
            clearEvent( event );
            return;

        case cmOK:
            {
            const long i = selected_();
            if( i < 0 )
            {
                setStatus_( "Pick a session to switch to." );
                clearEvent( event );
                return;
            }
            const SessionOp op = sessionSwitch_( (std::size_t) i );
            if( op != soOK )
            {
                setStatus_( sessionOpMessage_( op ) );
                clearEvent( event );
                return;
            }
            // Switched: fall through to the base, which closes the box.
            }
            break;

        default:
            break;
        }
    }
    TDialog::handleEvent( event );
}

void TApp::showSessions()
{
    // The windowed front shows its native twin when the kit has one.
    if( gPmDialogs && gPmDialogs->sessions && gPmDialogs->sessions() )
        return;

    SessionsDialog *d = new SessionsDialog();
    execDialog_( d );
    TObject::destroy( d );
    focusInput_();
}

/* The sessions list's data path for a native PM twin (pmdialogs.h).
   The rows carry identity the tvision way -- the ordinal that opens
   the label -- and the verbs answer in the codes the dialog turns
   into words, so nothing about turns or transcripts crosses the
   library boundary.  Busy is asked at the act, not at the dialog: a
   turn that finished while the box was open must not have made every
   button a lie. */
extern "C" int pmSessionsCount( void )
{
    return (int) g_sessions_.count();
}

static std::string g_sessLabel_;     // the row text, valid till the next row
static std::string g_sessMenuLabel_;  // ditto, menu grammar (no "<- here")

/* The Sessions menu's row: the ordinal and the title, and nothing
   else -- the "<- here" tail belongs to the dialog's list, where the
   row has room; a menu says "current" with a check mark, which the
   driver sets from pmSessionsActive.  Tildes are flattened because a
   menu engine eats them as mnemonic markers: a title that contains
   one must not lose a letter or grow a phantom hot key. */
extern "C" const char *pmSessionsMenuLabel( int i )
{
    if( i < 0 || (std::size_t) i >= g_sessions_.count() )
        return "";
    std::string label = atui::core::toString( (long) ( i + 1 ) ) + ". "
                      + g_sessions_.session( (std::size_t) i ).title;
    for( std::size_t c = 0; c < label.size(); ++c )
        if( label[ c ] == '~' )
            label[ c ] = '-';
    g_sessMenuLabel_ = label;
    return g_sessMenuLabel_.c_str();
}

/* A menu row pick, posted in from the driver's window procedure.
   The dialog's verb does the rest -- guard, park, marker line, and
   the refresh that brings this very menu back up to date. */
extern "C" void pmMenuSessionChosen( unsigned index )
{
    applySessionOp_( sessionSwitch_( (std::size_t) index ) );
}

extern "C" const char *pmSessionsLabel( int i )
{
    if( i < 0 || (std::size_t) i >= g_sessions_.count() )
        return "";
    g_sessLabel_ = sessionLabel_( (std::size_t) i );
    return g_sessLabel_.c_str();
}

extern "C" int pmSessionsActive( void )
{
    return (int) g_sessions_.activeIndex();
}

extern "C" int pmSessionsNew( const char *title )
{
    // Named for the reason at the first `status` above: a conditional of two
    // strings will not bind to the const reference the call takes, on Borland.
    const std::string name = title ? std::string( title ) : std::string();
    return (int) sessionNew_( name );
}

extern "C" int pmSessionsRename( int i, const char *title )
{
    if( i < 0 )
        return soNoRow;
    const std::string name = title ? std::string( title ) : std::string();
    return (int) sessionRename_( (std::size_t) i, name );
}

extern "C" int pmSessionsDelete( int i )
{
    if( i < 0 )
        return soNoRow;
    return (int) sessionDelete_( (std::size_t) i );
}

extern "C" int pmSessionsSwitch( int i )
{
    if( i < 0 )
        return soNoRow;
    return (int) sessionSwitch_( (std::size_t) i );
}

// Once per run, deal with writes the last run did not finish.
//
// Called from the periodic timer rather than from the desktop's construction: a
// modal box needs a desktop to be modal on, and during initDeskTop() the one
// TVision is building is not yet TProgram::deskTop, which is what makes a dialog
// clickable.
void maybeRecoverInterruptedWrites_()
{
    static bool done = false;
    if( done ) return;
    done = true;

    if( !atui::core::journal::enabled() ) return;

    std::vector<atui::core::journal::Entry> broken;
    atui::core::journal::interrupted( broken );
    if( broken.empty() ) return;

    // First clear the entries that turned out to be paperwork: the file still
    // holds the bytes the copy holds, so the write never happened and there is
    // nothing to recover. Asking about those would teach the user to say no.
    std::vector<atui::core::journal::Entry> real;
    for( std::size_t i = 0; i < broken.size(); ++i )
    {
        std::string err;
        if( atui::core::journal::compareTarget( broken[i] ).empty() )
        {
            atui::core::journal::discard( broken[i], err );
            if( g_transcript_ )
            {
                g_transcript_->appendStatus(
                    "undo journal: an interrupted write had never reached "
                    + undoPath_( broken[i].target ) + "; nothing to recover" );
            }
        }
        else
            real.push_back( broken[i] );
    }

    // One dialog each. These are rare - a copy exists per interrupted write, and
    // a run that was killed mid-edit is not a normal event - and each one is
    // about a different file, which a single summary box cannot act on.
    int asked = 0;
    for( std::size_t i = 0; i < real.size(); ++i )
    {
        if( asked >= 3 )
        {
            if( g_transcript_ )
            {
                atui::core::Fmt s;
                s << ( real.size() - i )
                  << " more interrupted write(s) are in the undo journal ("
                  << atui::core::journal::dir() << "); File > Undo lists them.";
                g_transcript_->appendStatus( s.str() );
            }
            break;
        }
        ++asked;

        const atui::core::journal::Entry &e = real[i];
        atui::core::Fmt body;
        body << "atui stopped while it was writing\n\n  " << e.target << "\n\n"
             << "That file " << atui::core::journal::compareTarget( e )
             << ". The copy from before the write is still saved, at\n\n  "
             << e.preImage << "\n\n("
             << atui::core::journal::humanBytes( e.bytes ) << ", " << e.stamp
             << ")\n\nPut the saved copy back over the file?";

        // Default No: the file on disk might be good, and the copy might be
        // worse. Nothing is lost by answering no - the entry stays in the
        // journal and File > Undo still offers it.
        if( !askYesNo_( "Interrupted write", body.str() ) )
        {
            if( g_transcript_ )
            {
                g_transcript_->appendStatus( "left " + undoPath_( e.target )
                    + " as it is; the saved copy is still in the journal" );
            }
            continue;
        }

        // `consented` is true here: the person has just been shown this file, by
        // name, and answered yes about putting it back.
        std::string message;
        const RestoreResult r = restoreEntry_( e, true, message );
        if( g_transcript_ )
        {
            const std::string status = r == urDone ? message
                                                   : "not restored: " + message;
            g_transcript_->appendStatus( status );   // named: see the first `status`
        }
        // A restore that failed is worth a box of its own: the transcript line
        // scrolls, and "the copy is still at <path>" is the sentence that keeps
        // the user from thinking the file is gone.
        if( r == urFailed ) showNote_( "Could not restore", message );
    }
}

// Declared in app.h; writes the anonymous-namespace global above, which is visible by
// name from here because an unnamed namespace is used by its enclosing scope in the
// translation unit that declares it.
void setStartupMessage( const std::string &text )
{
    g_startupMessage = text;
}

// Declared in app.h.  The windowed front's answer is the one that matters: the
// Windows 10 box showed the windowed image refusing to start with "atui draws on
// a terminal, and there is not one here", because a GUI-subsystem process started
// from Explorer or Start-Process has no console and its standard handles are not
// character devices.  The same image under wine made a window, because wine had
// handed it the console of the shell that ran it -- which is why the gate looked
// harmless until it was measured on the machine it is meant for.
bool frontNeedsTerminal()
{
    return !THardwareInfo::windowed();
}

int run_app()
{
    // Apply persisted settings (theme + provider) before the UI is built,
    // so the palette and endpoint reflect the saved config.
    atui::settings::loadAll();

    // Before the TApp, on purpose: tvision saves the dispositions in force when it
    // takes the console over and calls them from its own handler, so installing here
    // means a stop restores the screen AND sets the flag.  Installed later it would
    // replace tvision's handler, and the terminal would go out wrong.
    atui::core::installShutdownHandlers();

    // Read once, here, rather than from the tick: it never changes, and the tick has
    // better things to do than parse a string fifty times a second.
    g_quitAfterMs_ = quitAfterMs_();

    TApp app;

    // The desk is built by the constructor above (TProgInit runs the init handlers),
    // so the prompt is real here. Asking now costs nothing the loop has to wait for:
    // `processMessage_()` starts the turn and returns, and the turn is stepped by the
    // timer that starts with `run()`.
    if( !g_startupMessage.empty() )
    {
        if( g_prompt_ != 0 )
        {
            g_prompt_->setText( g_startupMessage );
            g_prompt_->drawView();
            processMessage_();
        }
        else if( THardwareInfo::windowed() )
        {
            // The windowed front has no prompt view to fill -- but the
            // entry field's submit path is open, and it means exactly
            // this: the Enter key, pressed from the command line.
            pmPromptSubmit( g_startupMessage.c_str() );
        }
        core::clearAll( g_startupMessage );
    }

    app.run();
    return 0;
}

} // namespace atui::tui
} // namespace atui
