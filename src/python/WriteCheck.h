#pragma once

#include <QString>
#include <functional>

namespace bl::python {

enum class Permission { Deny, Once, Conversation };

struct WritePolicy {
    std::function<Permission(const QString&)> ask;
    std::function<bool()> stopped;
    bool allowed = false;
};

// Scoped to a single tool execution. The policy lives with the conversation.
class WriteCheck {
public:
    explicit WriteCheck(WritePolicy& policy);
    ~WriteCheck();
    WriteCheck(const WriteCheck&) = delete;
    WriteCheck& operator=(const WriteCheck&) = delete;

    static void install();
    static bool active();
    static bool stopped();
    static void confirm(const QString& operation);

private:
    WritePolicy* m_previous;
};

} // namespace bl::python
