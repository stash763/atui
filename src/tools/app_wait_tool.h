// app_wait: breathe between acts. See app_wait_tool.cpp.
//
// C++98.
#ifndef ATUI_TOOLS_APP_WAIT_TOOL_H
#define ATUI_TOOLS_APP_WAIT_TOOL_H

#include "tools/tool.h"

namespace atui {
namespace tools {

class AppWaitTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    // No approval, which is the honest answer rather than a lapse: the whole of
    // this tool is a delay of at most 15 s (the clamp in execute), so there is no
    // effect for a person to weigh, and asking "wait 40 ms?" teaches the person at
    // the keyboard that this prompt means press yes. The other desktop acts ask
    // because they touch another program; this one waits.
    bool requiresApproval() const { return false; }
    std::string approvalSummary( const std::string &argumentsJson ) const;
    std::string callPreview( const std::string &argumentsJson ) const;
};

extern AppWaitTool g_appWaitTool;

} // namespace atui::tools
} // namespace atui

#endif // ATUI_TOOLS_APP_WAIT_TOOL_H
