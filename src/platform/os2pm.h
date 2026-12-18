// The one thing a thread of this process has to do before PM will answer it:
// own a message queue.  OS/2 PM backends only.
//
// Included after <os2.h> (with INCL_WIN) by the two files that talk to PM --
// screen_os2.cpp's listing and appman_os2.cpp's hands.  They need the same
// thing, so it is one header rather than a rule each file remembers
// differently.
//
// The measured fact, twice on the eCS box 2026-12-18 (tools/os2/probe_title.cpp):
//
//   * `WinQueryWindowText` and `WinQueryWindowTextLength` answer 0 on a thread
//     that owns no message queue, and leave WinGetLastError at 0x00081036 --
//     PMERR_NO_MSG_QUEUE in pmerr.h.
//   * The same thread, after one `WinCreateMsgQueue`, gets the titles back from
//     the same handles with error 0: `atui`, `CMD.EXE`, `TELNETD.EXE`,
//     `FTPD.EXE`, `CAD-Popup`, `Telnet Session`, `Desktop`.  Nothing else about
//     the thread changed.
//   * What a queue is NOT needed for, from the same runs: the geometry
//     (`WinQueryWindow`, `WinQueryWindowPos`), the class
//     (`WinQueryClassName`), the acts (`WinPostMsg`, which the E probe drove
//     through a live window procedure from an anchor session with no queue), and
//     the whole capture path -- which is exactly why the capture kept writing
//     correct BMPs from a thread whose window titles all read empty.
//
// That is the whole story of why the PM image listed a desktop of windows with
// no names: its tools run on the turn thread (core/thread.h), which never made
// a queue.  Titles are on the frame after all -- the earlier reading that they
// lived on a child was this failure seen from the wrong side, and the child
// walk it justified is gone.
//
// Why a guard held for the length of one call:
//
//   * Asking twice is harmless and provably not destructive: a second
//     `WinCreateMsgQueue` on a thread that already owns one answers NULL with
//     0x1052 (PMERR_MSG_QUEUE_ALREADY_EXISTS) and leaves the first queue
//     working -- measured, phase C of the probe, where the desktop still
//     answered afterwards.  So a queue this guard did not create is a queue it
//     cannot take away, which is what keeps the UI thread's own queue (tvision
//     made that one) safe when a tool call lands on the UI thread instead.
//   * The turn thread is started afresh for each turn, so a queue left behind
//     would be left behind once per turn.  What PM does with a queue whose
//     thread has ended is not measured here, so this leaves nothing for it to
//     do: create at the top of the call, destroy at the bottom, one queue per
//     call at most.
#ifndef ATUI_PLATFORM_OS2PM_H
#define ATUI_PLATFORM_OS2PM_H

#if defined( ATUI_HAVE_OS2_PM )

namespace atui {
namespace platform {

// Owns a message queue for the calling thread for as long as it lives, if the
// thread did not have one.  Nothing about it is reported: a call that still
// cannot get an answer says so itself, in the error text of the call that
// failed.
class PmMessageQueue
{
public:
    PmMessageQueue()
        : mine_( 0 )
    {
        // A second WinInitialize hands back the process's anchor; the two
        // backends already rely on that for their own anchors.
        const HAB hab = WinInitialize( 0 );
        if( hab != 0 )
            mine_ = WinCreateMsgQueue( hab, 0 );
    }

    ~PmMessageQueue()
    {
        if( mine_ != 0 )
            WinDestroyMsgQueue( mine_ );
    }

private:
    // Not copyable: a second copy would destroy the queue twice.
    PmMessageQueue( const PmMessageQueue & );
    PmMessageQueue &operator=( const PmMessageQueue & );

    HMQ mine_;
};

} // namespace platform
} // namespace atui

#endif // ATUI_HAVE_OS2_PM
#endif // ATUI_PLATFORM_OS2PM_H
