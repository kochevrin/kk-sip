#include "ui/IncomingDialog.h"

#include "sip/SipEngine.h"
#include "ui/Icons.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

IncomingDialog::IncomingDialog(SipEngine *engine, int callId, const QString &caller, const QString &number,
                               const QString &accountTitle, QWidget *parent)
    // Never takes keyboard focus: people are often typing elsewhere when a call comes in, and a
    // focused Answer button would pick the call up on the next space or Enter. Mouse only.
    : QWidget(parent, Qt::Window | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus)
    , m_engine(engine)
    , m_callId(callId)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(tr("Incoming call"));
    setWindowIcon(Icons::app());

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 12, 16, 12);

    auto *who = new QLabel(caller.isEmpty() ? number : caller, this);
    QFont f = who->font();
    f.setPointSizeF(f.pointSizeF() * 1.5);
    f.setBold(true);
    who->setFont(f);
    who->setAlignment(Qt::AlignCenter);
    layout->addWidget(who);

    if (!caller.isEmpty() && caller != number) {
        auto *num = new QLabel(number, this);
        num->setAlignment(Qt::AlignCenter);
        layout->addWidget(num);
    }
    auto *acc = new QLabel(tr("to %1").arg(accountTitle), this);
    acc->setAlignment(Qt::AlignCenter);
    acc->setObjectName(QStringLiteral("muted"));
    layout->addWidget(acc);
    layout->addSpacing(8);

    auto *buttons = new QHBoxLayout;
    auto *answer = new QPushButton(Icons::callWhite(), tr("Answer"), this);
    auto *reject = new QPushButton(Icons::hangupWhite(), tr("Reject"), this);
    answer->setMinimumHeight(36);
    reject->setMinimumHeight(36);
    answer->setObjectName(QStringLiteral("answerButton"));
    reject->setObjectName(QStringLiteral("hangupButton"));
    answer->setFocusPolicy(Qt::NoFocus);
    reject->setFocusPolicy(Qt::NoFocus);
    buttons->addWidget(answer);
    buttons->addWidget(reject);
    layout->addLayout(buttons);

    connect(answer, &QPushButton::clicked, this, [this] {
        m_engine->answer(m_callId);
        close();
    });
    connect(reject, &QPushButton::clicked, this, [this] {
        m_engine->hangup(m_callId);
        close();
    });
    // Answered elsewhere (call panel) or caller gave up.
    connect(m_engine, &SipEngine::callChanged, this, [this](int id) {
        if (id == m_callId && m_engine->call(id).state != CallView::Incoming)
            close();
    });
    connect(m_engine, &SipEngine::callEnded, this, [this](const CallView &c) {
        if (c.id == m_callId)
            close();
    });

    // Right click copies the caller's number, same as on the call panel.
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this, number](const QPoint &pos) {
        QMenu menu(this);
        menu.addAction(Icons::get(QStringLiteral("edit-copy")), tr("Copy number"), this,
                       [number] { QApplication::clipboard()->setText(number); });
        menu.exec(mapToGlobal(pos));
    });

    adjustSize();
    resize(qMax(280, width()), height());
}
