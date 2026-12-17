// app_close / app_click / app_get_text / app_set_text / app_send_msg: the
// window acts, one file each, sharing one argument shape ("handle" plus
// the act's payload). See the .cpp files and platform/appman.h for the
// measurements that bound what these may post.
//
// The five are not all acts: app_get_text reads. It lives here because it
// shares the handle grammar and the matching, and because the thing that
// makes it different -- that it asks the target instead of telling it --
// is a property of the same door.
//
// C++98.
#ifndef ATUI_TOOLS_APP_WINDOW_TOOLS_H
#define ATUI_TOOLS_APP_WINDOW_TOOLS_H

#include "tools/tool.h"

namespace atui {
namespace tools {

class AppCloseTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    bool requiresApproval() const { return true; }
    PermissionSubject permissionSubject(
        const std::string &argumentsJson ) const;
    std::string approvalSummary( const std::string &argumentsJson ) const;
    std::string callPreview( const std::string &argumentsJson ) const;
};

class AppClickTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    bool requiresApproval() const { return true; }
    PermissionSubject permissionSubject(
        const std::string &argumentsJson ) const;
    std::string approvalSummary( const std::string &argumentsJson ) const;
    std::string callPreview( const std::string &argumentsJson ) const;
};

class AppGetTextTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    // requiresApproval() deliberately inherits the base answer. This sends
    // a message at another program, so it is not nothing, but it asks that
    // program to report rather than to change, and a person weighing a read
    // has nothing to weigh. It is also what makes GUI testing work in the
    // default configuration: launch, wait, read, without a switch.
    std::string callPreview( const std::string &argumentsJson ) const;
};

class AppSetTextTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    bool requiresApproval() const { return true; }
    PermissionSubject permissionSubject(
        const std::string &argumentsJson ) const;
    std::string approvalSummary( const std::string &argumentsJson ) const;
    std::string callPreview( const std::string &argumentsJson ) const;
};

class AppSendMsgTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    bool requiresApproval() const { return true; }
    PermissionSubject permissionSubject(
        const std::string &argumentsJson ) const;
    std::string approvalSummary( const std::string &argumentsJson ) const;
    std::string callPreview( const std::string &argumentsJson ) const;
};

extern AppCloseTool g_appCloseTool;
extern AppClickTool g_appClickTool;
extern AppGetTextTool g_appGetTextTool;
extern AppSetTextTool g_appSetTextTool;
extern AppSendMsgTool g_appSendMsgTool;

} // namespace atui::tools
} // namespace atui

#endif // ATUI_TOOLS_APP_WINDOW_TOOLS_H
