#pragma once
// AgentService — one request to the terminal's AI model, no tools. Added after
// API version 1, so it is obtained by IID:
//
//   auto* agent = static_cast<fincept::plugin::IAgent*>(host->query_service(FINCEPT_PLUGIN_AGENT_IID));
//
// nullptr on a terminal that does not have it. The rules of HostServices.h hold:
// Qt and the C++ standard library only, GUI thread, the host owns the pointer.

#include <QObject>
#include <QString>

#include <functional>

namespace fincept::plugin {

struct AgentRequest {
    QString instructions; ///< the whole system prompt of the request
    QString prompt;
    int timeout_ms = 180000; ///< 0 or less = the default
};

struct AgentReply {
    bool ok = false;
    bool cancelled = false; ///< stopped by cancel() or the user; ok is false
    QString text;           ///< the answer, when ok
    QString error;          ///< when not ok
    /// Who answered, to show the user. When another model stood in for the one
    /// they chose, a sentence saying so. Empty when the request never ran.
    QString model;
};

/// One request to the terminal's AI model (AI Chat's choice), no tools, no
/// history and no memory: the answer is only text, so a prompt may quote
/// untrusted material. Treat the answer as untrusted too. The plugin never sees
/// a credential. A request may wait behind a running AI Chat answer.
///
/// A run may cost the user credits: start one only from a user action.
class IAgent {
  public:
    /// Whether a run can start now. When not, `why_not` (may be null) gets a
    /// sentence for the user.
    virtual bool available(QString* why_not) = 0;
    /// The model a request would go to now; empty when there is none.
    virtual QString model() = 0;
    /// `context` scopes the callback, as in IHttp: once it is destroyed the run
    /// is stopped and the callback never runs. Otherwise the callback runs
    /// exactly once, always later and never from inside run(). Returns the run's
    /// id for cancel(); 0 (nothing started, no callback) when `context` or
    /// `callback` is null.
    virtual quint64 run(const AgentRequest& request, const QObject* context,
                        std::function<void(const AgentReply&)> callback) = 0;
    /// Stops a run of this plugin; its callback gets `cancelled`. Any other id
    /// is ignored.
    virtual void cancel(quint64 id) = 0;

  protected:
    ~IAgent() = default;
};

} // namespace fincept::plugin

#define FINCEPT_PLUGIN_AGENT_IID "in.fincept.terminal.Agent/1"
