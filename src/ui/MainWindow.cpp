#include "ui/MainWindow.h"

#include "core/BusyMarker.h"
#include "core/Database.h"
#include "core/Settings.h"
#include "core/SipUri.h"
#include "core/UpdateChecker.h"
#include "ui/AccountDialog.h"
#include "ui/AccountSwitcher.h"
#include "ui/CallPanel.h"
#include "ui/ContactsTab.h"
#include "ui/DialerTab.h"
#include "ui/ElidedLabel.h"
#include "ui/HistoryTab.h"
#include "ui/Icons.h"
#include "ui/IncomingDialog.h"
#include "ui/SettingsDialog.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QPushButton>
#include <QMouseEvent>
#include <QPainter>
#include <QWindow>
#include <QComboBox>
#include <QFrame>
#include <QTabBar>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QShortcut>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

MainWindow::MainWindow(SipEngine *engine, Database *db, QWidget *parent)
    : QWidget(parent)
    , m_engine(engine)
    , m_db(db)
{
    setWindowTitle(QStringLiteral("kk-sip"));
    setWindowIcon(Icons::app());

    // Our own slim title strip instead of the window manager's frame (the user asked for
    // no thick borders); "System window frame" in Settings brings the native one back.
    m_frameless = !Settings::instance().systemFrame;
    if (m_frameless) {
        setWindowFlag(Qt::FramelessWindowHint);
        // Transparent corners so we can draw rounded ones like the desktop's windows.
        setAttribute(Qt::WA_TranslucentBackground);
    }

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(m_frameless ? QMargins(6, 0, 6, 6) : QMargins(6, 6, 6, 6));
    layout->setSpacing(6);
    if (m_frameless) {
        m_titleBar = createTitleBar();
        layout->addWidget(m_titleBar);
    }

    // Left column: account, current calls, dial pad (and in the compact view the other
    // tabs). Right column, wide view only: history and contacts.
    auto *body = new QHBoxLayout;
    body->setSpacing(10);
    m_leftColumn = new QWidget(this);
    auto *left = new QVBoxLayout(m_leftColumn);
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(6);

    // Account switcher + menu
    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    m_accountBox = new AccountSwitcher(m_engine, this);
    m_accountBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_accountBox->setFocusPolicy(Qt::TabFocus);
    top->addWidget(m_accountBox, 1);

    auto *menuButton = new QToolButton(this);
    Icons::setThemed(menuButton, QStringLiteral("menu"));
    menuButton->setToolTip(tr("Menu"));
    menuButton->setPopupMode(QToolButton::InstantPopup);
    menuButton->setFocusPolicy(Qt::TabFocus);
    auto *menu = new QMenu(menuButton);
    menu->addAction(Icons::get(QStringLiteral("configure")), tr("Settings…"), this, &MainWindow::openSettings);
    m_wideAction = menu->addAction(Icons::get(QStringLiteral("view-split-left-right")), tr("Wide view"));
    m_wideAction->setObjectName(QStringLiteral("wideView"));
    m_wideAction->setCheckable(true);
    m_wideAction->setToolTip(tr("History and contacts next to the dial pad"));
    connect(m_wideAction, &QAction::triggered, this, &MainWindow::setWideView);
    menu->addAction(Icons::get(QStringLiteral("system-software-update")), tr("Check for updates…"), this,
                    [this] {
                        m_manualCheck = true;
                        m_updates->check(true);
                    });
    m_dndAction = menu->addAction(Icons::get(QStringLiteral("notifications-disabled")), tr("Do not disturb"));
    m_dndAction->setCheckable(true);
    m_dndAction->setChecked(Settings::instance().doNotDisturb);
    auto *darkAction = menu->addAction(Icons::get(QStringLiteral("weather-clear-night")), tr("Dark theme"));
    darkAction->setObjectName(QStringLiteral("darkTheme"));
    darkAction->setCheckable(true);
    darkAction->setChecked(Theme::isDark());
    // "Follow system" can flip it behind our back.
    connect(Theme::Notifier::instance(), &Theme::Notifier::changed, darkAction,
            [darkAction] { darkAction->setChecked(Theme::isDark()); });
    connect(darkAction, &QAction::triggered, this, [](bool dark) {
        Settings &s = Settings::instance();
        s.theme = dark ? QStringLiteral("dark") : QStringLiteral("light");
        s.save();
        Theme::apply(dark ? Theme::Mode::Dark : Theme::Mode::Light);
    });
    menu->addSeparator();
    menu->addAction(tr("About kk-sip"), this, [this] {
        QMessageBox::about(this, tr("About kk-sip"),
                           tr("<b>kk-sip %1</b><br>Minimal SIP softphone for Linux and Windows.<br>"
                              "Built on PJSIP and Qt. License: GPL-2.0-or-later.")
                               .arg(QStringLiteral(KKSIP_VERSION)));
    });
    menu->addAction(Icons::get(QStringLiteral("application-exit")), tr("Quit"), this, &MainWindow::quit);
    menuButton->setMenu(menu);
    top->addWidget(menuButton);
    left->addLayout(top);

    m_callPanel = new CallPanel(m_engine, [this](const QString &n) { return nameFor(n); }, this);
    left->addWidget(m_callPanel);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("mainTabs"));
    m_tabs->setDocumentMode(true);
    m_dialer = new DialerTab(m_db, this);
    m_history = new HistoryTab(m_db, this);
    m_contacts = new ContactsTab(m_db, m_engine, this);
    m_tabs->addTab(m_dialer, tr("Dial"));
    m_tabs->addTab(m_history, tr("History"));
    m_tabs->addTab(m_contacts, tr("Contacts"));
    left->addWidget(m_tabs, 1);
    body->addWidget(m_leftColumn, 1);

    m_divider = new QFrame(this);
    m_divider->setObjectName(QStringLiteral("columnDivider"));
    m_divider->setFixedWidth(1);
    m_divider->hide();
    body->addWidget(m_divider);

    m_sideTabs = new QTabWidget(this);
    m_sideTabs->setObjectName(QStringLiteral("sideTabs"));
    m_sideTabs->setDocumentMode(true);
    m_sideTabs->hide();
    body->addWidget(m_sideTabs, 1);
    layout->addLayout(body, 1);

    // Status line: registration state or the last error (cut with "…", the whole text in
    // the tooltip), and on the right a link when a newer release is out.
    auto *statusRow = new QHBoxLayout;
    statusRow->setSpacing(8);
    m_status = new ElidedLabel(this);
    m_status->setObjectName(QStringLiteral("statusLabel"));
    m_status->setTextFormat(Qt::PlainText);
    QFont sf = m_status->font();
    sf.setPointSizeF(sf.pointSizeF() * 0.9);
    m_status->setFont(sf);
    statusRow->addWidget(m_status, 1);
    m_updateLink = new QPushButton(this);
    m_updateLink->setObjectName(QStringLiteral("updateLink"));
    m_updateLink->setFlat(true);
    m_updateLink->setCursor(Qt::PointingHandCursor);
    m_updateLink->setFocusPolicy(Qt::NoFocus);
    m_updateLink->setFont(sf);
    m_updateLink->hide();
    statusRow->addWidget(m_updateLink);
    layout->addLayout(statusRow);

    connect(m_dialer, &DialerTab::callRequested, this, &MainWindow::dial);
    connect(m_dialer, &DialerTab::keyPressed, this, &MainWindow::onKeypad);
    connect(m_history, &HistoryTab::callRequested, this, &MainWindow::dial);
    connect(m_contacts, &ContactsTab::callRequested, this, &MainWindow::dial);
    for (QTabWidget *tabs : {m_tabs, m_sideTabs})
        connect(tabs, &QTabWidget::currentChanged, this, [this, tabs](int index) {
            if (tabs->widget(index) == m_history)
                setMissed(0);
        });

    connect(m_accountBox, &AccountSwitcher::enableRequested, this, &MainWindow::setAccountEnabled);
    connect(m_accountBox, &AccountSwitcher::settingsRequested, this, &MainWindow::openSettings);
    connect(m_accountBox, &AccountSwitcher::currentChanged, this, [this] {
        const QString id = m_accountBox->currentId();
        if (!id.isEmpty() && id != Settings::instance().currentAccountId) {
            Settings::instance().currentAccountId = id;
            Settings::instance().save();
        }
        updateStatus();
        updateBlfTargets(); // lamps that follow the selected account
    });
    connect(m_dndAction, &QAction::toggled, this, [this](bool on) {
        m_engine->setDoNotDisturb(on);
        Settings::instance().doNotDisturb = on;
        Settings::instance().save();
        updateStatus();
        updateTray();
    });

    connect(m_engine, &SipEngine::regStateChanged, this, [this] {
        updateAccountIcons();
        updateStatus();
        updateTray();
    });
    connect(m_engine, &SipEngine::incomingCall, this, &MainWindow::onIncoming);
    connect(Theme::Notifier::instance(), &Theme::Notifier::changed, this, [this] {
        updateAccountIcons();
        m_history->reload();
    });
    connect(m_engine, &SipEngine::callEnded, this, &MainWindow::onCallEnded);
    // Keeps the administrator's update script from closing kk-sip during a call.
    BusyMarker::set(false); // left over if kk-sip ended during a call
    auto busy = [this] { BusyMarker::set(!m_engine->calls().isEmpty()); };
    connect(m_engine, &SipEngine::callChanged, this, busy);
    connect(m_engine, &SipEngine::callEnded, this, busy);

    auto *settingsShortcut = new QShortcut(QKeySequence::Preferences, this);
    connect(settingsShortcut, &QShortcut::activated, this, &MainWindow::openSettings);
    auto *quitShortcut = new QShortcut(QKeySequence::Quit, this);
    connect(quitShortcut, &QShortcut::activated, this, &MainWindow::quit);

    reloadAccountBox();
    setupTray();
    updateStatus();
    connect(m_db, &Database::contactsChanged, this, &MainWindow::updateBlfTargets);
    updateBlfTargets();

    // On Wayland the compositor ignores the position part; KWin's rule handles it (main.cpp).
    if (Settings::instance().rememberPosition)
        restoreGeometry(Settings::instance().windowGeometry);
    setWideView(Settings::instance().wideView); // fixes the size, whatever was saved
    m_dialer->setFocus(); // not the account button: its focus ring looked like an error

    if (Settings::instance().accounts.isEmpty())
        QTimer::singleShot(300, this, &MainWindow::openSettings);
    else if (!Settings::instance().pendingCredentials.isEmpty())
        QTimer::singleShot(300, this, &MainWindow::askCredentials);

    setupUpdates();
}

// --- Frameless window -------------------------------------------------------

QWidget *MainWindow::createTitleBar()
{
    auto *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("titleBar"));
    bar->setFixedHeight(32);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(2, 0, 0, 0);
    h->setSpacing(2);

    auto *icon = new QLabel(bar);
    icon->setPixmap(Icons::app().pixmap(16, 16));
    auto *title = new QLabel(QStringLiteral("kk-sip"), bar);
    title->setObjectName(QStringLiteral("muted"));
    h->addWidget(icon);
    h->addSpacing(4);
    h->addWidget(title);
    h->addStretch(1);

    // Muted glyphs that light up under the mouse (white on the red close button).
    auto makeButton = [this, bar](const QString &name, const QString &icon, const QString &tip, bool closeButton) {
        auto *b = new QToolButton(bar);
        b->setObjectName(name);
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedSize(30, 24);
        b->setIconSize(QSize(14, 14));
        auto paint = [b, icon, closeButton] {
            const Theme::Colors &c = Theme::colors();
            b->setIcon(Icons::tinted(icon, c.muted, closeButton ? QColor(Qt::white) : c.foreground));
        };
        paint();
        connect(Theme::Notifier::instance(), &Theme::Notifier::changed, b, paint);
        return b;
    };
    auto *wide = makeButton(QStringLiteral("titleButton"), QStringLiteral("wide-view"),
                            tr("Wide view: history and contacts next to the dial pad"), false);
    wide->setCheckable(true);
    connect(wide, &QToolButton::clicked, this, &MainWindow::setWideView);
    m_wideButton = wide;
    auto *minimize = makeButton(QStringLiteral("titleButton"), QStringLiteral("minimize"), tr("Minimize"), false);
    auto *close = makeButton(QStringLiteral("titleCloseButton"), QStringLiteral("close"), tr("Close"), true);
    connect(minimize, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(close, &QToolButton::clicked, this, &QWidget::close);
    h->addWidget(wide);
    h->addSpacing(4);
    h->addWidget(minimize);
    h->addWidget(close);

    // Drag the window by the strip (and its labels).
    for (QWidget *w : {bar, static_cast<QWidget *>(icon), static_cast<QWidget *>(title)})
        w->installEventFilter(this);
    return bar;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (m_frameless && event->type() == QEvent::MouseButtonPress
        && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton && windowHandle()) {
        windowHandle()->startSystemMove();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void MainWindow::mousePressEvent(QMouseEvent *event)
{
    if (m_frameless && event->button() == Qt::LeftButton && windowHandle()) {
        windowHandle()->startSystemMove();
        return;
    }
    QWidget::mousePressEvent(event);
}

// --- Compact / wide view -------------------------------------------------------

void MainWindow::setWideView(bool wide)
{
    m_wide = wide;
    if (wide) {
        for (QWidget *page : {static_cast<QWidget *>(m_history), static_cast<QWidget *>(m_contacts)}) {
            const int i = m_tabs->indexOf(page);
            if (i < 0)
                continue;
            const QString text = m_tabs->tabText(i);
            m_tabs->removeTab(i);
            m_sideTabs->addTab(page, text);
        }
        m_tabs->setCurrentWidget(m_dialer);
        // Same column width as the compact window, so the dial pad looks the same.
        const QMargins m = layout()->contentsMargins();
        m_leftColumn->setFixedWidth(CompactSize.width() - m.left() - m.right());
    } else {
        for (QWidget *page : {static_cast<QWidget *>(m_history), static_cast<QWidget *>(m_contacts)}) {
            const int i = m_sideTabs->indexOf(page);
            if (i < 0)
                continue;
            const QString text = m_sideTabs->tabText(i);
            m_sideTabs->removeTab(i);
            m_tabs->addTab(page, text);
        }
        m_leftColumn->setMinimumWidth(0);
        m_leftColumn->setMaximumWidth(QWIDGETSIZE_MAX);
    }
    m_tabs->tabBar()->setVisible(!wide);
    m_sideTabs->setVisible(wide);
    m_divider->setVisible(wide);
    m_wideAction->setChecked(wide);
    if (m_wideButton)
        m_wideButton->setChecked(wide);

    // Keep the top-left corner where it is; a fixed size also hides the maximize button.
    const QPoint corner = pos();
    setFixedSize(wide ? WideSize : CompactSize);
    move(corner);

    Settings &s = Settings::instance();
    if (s.wideView != wide) {
        s.wideView = wide;
        s.save();
    }
}

QTabWidget *MainWindow::tabsOf(QWidget *page) const
{
    return m_sideTabs->indexOf(page) >= 0 ? m_sideTabs : m_tabs;
}

bool MainWindow::isShowing(QWidget *page) const
{
    return isVisible() && tabsOf(page)->currentWidget() == page;
}

void MainWindow::showPage(QWidget *page)
{
    tabsOf(page)->setCurrentWidget(page);
}

QString MainWindow::historyTitle() const
{
    return m_missed > 0 ? tr("History (%1)").arg(m_missed) : tr("History");
}

void MainWindow::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    if (!m_frameless)
        return;
    // Same radius as the window decoration's corners (about 10px in Breeze-like and
    // Aurorae themes); the only frame is a 1px line.
    constexpr qreal radius = 10;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Theme::colors().border, 1));
    p.setBrush(palette().color(QPalette::Window));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

// --- Accounts / status ------------------------------------------------------

QString MainWindow::currentAccountId() const
{
    return m_accountBox->currentId();
}

QString MainWindow::accountTitle(const QString &id) const
{
    for (const AccountConfig &a : Settings::instance().accounts)
        if (a.id == id)
            return a.title();
    return {};
}

void MainWindow::reloadAccountBox()
{
    const Settings &s = Settings::instance();
    QString id = s.currentAccountId;
    const bool known = std::any_of(s.accounts.cbegin(), s.accounts.cend(),
                                   [&](const AccountConfig &a) { return a.id == id; });
    if (!known)
        id = s.accounts.isEmpty() ? QString() : s.accounts.first().id;
    m_accountBox->setCurrentId(id);
}

void MainWindow::updateAccountIcons()
{
    m_accountBox->refresh();
}

void MainWindow::setAccountEnabled(const QString &id, bool on)
{
    const AccountConfig *cfg = accountConfig(id);
    if (!cfg || cfg->enabled == on)
        return;
    if (on && (cfg->user.isEmpty() || cfg->password.isEmpty())) {
        ensureEnabled(id); // asks for the password
        return;
    }
    Settings &s = Settings::instance();
    for (AccountConfig &a : s.accounts)
        if (a.id == id)
            a.enabled = on;
    s.save();
    m_engine->applyAccounts(s.accounts);
    reloadAccountBox();
    updateStatus();
    updateBlfTargets();
}

void MainWindow::updateStatus()
{
    if (!m_transientMessage.isEmpty()) {
        m_status->setText(m_transientMessage);
        m_status->setToolTip(m_transientMessage);
        return;
    }
    const QString id = currentAccountId();
    QString text = id.isEmpty() ? tr("Add an account in Settings") : m_engine->regText(id);
    const AccountConfig *cfg = accountConfig(id);
    if (cfg && !cfg->enabled)
        text = cfg->user.isEmpty()       ? tr("No username: press Call to enter it")
               : cfg->password.isEmpty() ? tr("No password: press Call to enter it")
                                         : tr("Account is off: press Call to turn it on");
    if (m_engine->doNotDisturb())
        text = tr("Do not disturb") + QStringLiteral(" · ") + text;
    m_status->setText(text);
    m_status->setToolTip(text);
}

void MainWindow::showMessage(const QString &text)
{
    m_transientMessage = text;
    updateStatus();
    QTimer::singleShot(6000, this, [this, text] {
        if (m_transientMessage == text) {
            m_transientMessage.clear();
            updateStatus();
        }
    });
}

QString MainWindow::nameFor(const QString &number, const QString &sipName) const
{
    const QString contact = m_db->nameForNumber(number);
    return contact.isEmpty() ? sipName : contact;
}

// --- Calls -------------------------------------------------------------------

void MainWindow::dial(const QString &input)
{
    const QString number = SipUri::cleanNumber(input);
    if (number.isEmpty())
        return;
    const QString accountId = currentAccountId();
    if (accountId.isEmpty()) {
        showMessage(tr("No account to call from"));
        return;
    }
    if (!ensureEnabled(accountId))
        return;
    QString error;
    if (m_engine->makeCall(accountId, number, &error) < 0) {
        showMessage(tr("Call failed: %1").arg(error));
        return;
    }
    m_dialer->setLastDialed(number);
    m_dialer->setNumber(QString());
    showPage(m_dialer);
}

const AccountConfig *MainWindow::accountConfig(const QString &id) const
{
    for (const AccountConfig &a : Settings::instance().accounts)
        if (a.id == id)
            return &a;
    return nullptr;
}

bool MainWindow::ensureEnabled(const QString &id)
{
    const AccountConfig *cfg = accountConfig(id);
    if (!cfg || cfg->enabled)
        return cfg != nullptr;

    // Imported accounts come without a password: ask for it right here instead of sending
    // the user into Settings.
    AccountConfig edited = *cfg;
    edited.enabled = true;
    AccountDialog dlg(edited, this);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    edited = dlg.account();
    if (!edited.enabled)
        return false;

    Settings &s = Settings::instance();
    for (AccountConfig &a : s.accounts)
        if (a.id == id)
            a = edited;
    s.save();
    m_engine->applyAccounts(s.accounts);
    reloadAccountBox();
    updateStatus();
    return true;
}

// Accounts the administrator just set up: ask for what the policy leaves to the user
// (password, maybe the extension) right away, also when kk-sip started in the tray.
// Asked once; afterwards the status line says how to finish.
void MainWindow::askCredentials()
{
    Settings &s = Settings::instance();
    const QStringList ids = s.pendingCredentials;
    s.pendingCredentials.clear();
    for (const QString &id : ids)
        ensureEnabled(id);
    s.save();
}

void MainWindow::updateBlfTargets()
{
    QList<BlfTarget> targets;
    const QString current = currentAccountId();
    for (const Contact &c : m_db->contacts()) {
        if (!c.blf)
            continue;
        const QString account = c.blfAccount.isEmpty() ? current : c.blfAccount;
        if (!account.isEmpty())
            targets.append({c.id, account, c.number});
    }
    m_engine->setBlfTargets(targets);
}

void MainWindow::onKeypad(const QString &key)
{
    // During a live call the keypad sends DTMF (IVR menus), otherwise it types the number.
    for (const CallView &c : m_engine->calls()) {
        if (c.state == CallView::Active && !c.onHold) {
            m_engine->sendDtmf(c.id, key);
            return;
        }
    }
    m_dialer->appendDigit(key);
}

void MainWindow::onIncoming(int callId)
{
    const CallView c = m_engine->call(callId);
    auto *dlg = new IncomingDialog(m_engine, callId, nameFor(c.number, c.name), c.number,
                                   accountTitle(c.accountId));
    dlg->show(); // not activated: see IncomingDialog
    dlg->raise();
}

void MainWindow::onCallEnded(const CallView &c)
{
    HistoryEntry e;
    e.accountId = c.accountId;
    e.incoming = c.incoming;
    e.number = c.number;
    e.name = nameFor(c.number, c.name);
    e.startedAt = c.startedAt;
    if (c.answered) {
        e.status = HistoryEntry::Answered;
        e.duration = int(c.connectedAt.secsTo(QDateTime::currentDateTime()));
    } else if (c.incoming) {
        e.status = c.declined ? HistoryEntry::Declined : HistoryEntry::Missed;
    } else {
        e.status = HistoryEntry::Failed;
    }
    m_db->addHistory(e);

    if (e.status == HistoryEntry::Missed) {
        if (!isShowing(m_history))
            setMissed(m_missed + 1);
        if (m_tray)
            m_tray->showMessage(tr("Missed call"), e.name.isEmpty() ? e.number : e.name + QLatin1Char(' ') + e.number,
                                Icons::app(), 10000);
    } else if (!c.incoming && !c.answered && c.lastCode >= 300 && c.lastCode != 487) {
        // 487 = we cancelled ourselves; anything else is worth telling (busy, not found...).
        showMessage(tr("Call failed: %1 %2").arg(c.lastCode).arg(c.lastReason));
    }
}

void MainWindow::setMissed(int count)
{
    m_missed = count;
    QTabWidget *tabs = tabsOf(m_history);
    tabs->setTabText(tabs->indexOf(m_history), historyTitle());
    setWindowIcon(Icons::withBadge(Icons::app(), m_missed)); // the taskbar button too
    updateTray();
}

// --- Settings ----------------------------------------------------------------

void MainWindow::openSettings()
{
    SettingsDialog dlg(m_engine, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    dlg.commit();
    const Settings &s = Settings::instance();
    m_engine->applyAccounts(s.accounts);
    m_engine->applyAudioDevices(s.captureDevice, s.playbackDevice);
    m_engine->applyCodecs(s.codecs);
    m_engine->setRingtone(s.ringtoneFile);
    reloadAccountBox();
    m_history->reload();
    updateStatus();
    updateBlfTargets();
}

// --- Updates -----------------------------------------------------------------

void MainWindow::setupUpdates()
{
    m_updates = new UpdateChecker(this);
    connect(m_updateLink, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(m_updatePage); });
    connect(m_updates, &UpdateChecker::updateAvailable, this, [this](const QString &version, const QUrl &page) {
        const bool fresh = m_updateLink->isHidden() || m_updatePage != page;
        m_updatePage = page;
        m_updateLink->setText(tr("Update %1").arg(version));
        m_updateLink->setToolTip(tr("kk-sip %1 is out (you have %2). Open the download page.")
                                     .arg(version, QStringLiteral(KKSIP_VERSION)));
        m_updateLink->show();
        if (fresh && m_tray)
            m_tray->showMessage(tr("kk-sip update"), tr("Version %1 is available.").arg(version), Icons::app(), 10000);
        if (m_manualCheck) {
            m_manualCheck = false;
            if (QMessageBox::question(this, tr("Updates"),
                                      tr("kk-sip %1 is available (you have %2). Open the download page?")
                                          .arg(version, QStringLiteral(KKSIP_VERSION)))
                == QMessageBox::Yes)
                QDesktopServices::openUrl(page);
        }
    });
    connect(m_updates, &UpdateChecker::upToDate, this, [this] {
        m_manualCheck = false;
        QMessageBox::information(this, tr("Updates"),
                                 tr("You have the latest version, %1.").arg(QStringLiteral(KKSIP_VERSION)));
    });
    connect(m_updates, &UpdateChecker::failed, this, [this](const QString &error) {
        m_manualCheck = false;
        QMessageBox::warning(this, tr("Updates"), tr("Could not check for updates: %1").arg(error));
    });

    // Once shortly after start, then daily; never while the setting is off.
    auto automatic = [this] {
        if (Settings::instance().checkUpdates)
            m_updates->check(false);
    };
    QTimer::singleShot(20000, this, automatic);
    auto *daily = new QTimer(this);
    daily->setInterval(24 * 60 * 60 * 1000);
    connect(daily, &QTimer::timeout, this, automatic);
    daily->start();
}

// --- Window / tray -----------------------------------------------------------

void MainWindow::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        // Started with the session before the panel: try again for a few minutes.
        static int attempts = 0;
        if (++attempts < 60)
            QTimer::singleShot(3000, this, &MainWindow::setupTray);
        return;
    }
    m_tray = new QSystemTrayIcon(Icons::app(), this);
    auto *menu = new QMenu(this);
    menu->addAction(tr("Show"), this, &MainWindow::showAndRaise);
    menu->addAction(m_dndAction);
    menu->addSeparator();
    menu->addAction(Icons::get(QStringLiteral("application-exit")), tr("Quit"), this, &MainWindow::quit);
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason != QSystemTrayIcon::Trigger)
            return;
        if (isVisible() && isActiveWindow())
            hide();
        else
            showAndRaise();
    });
    connect(m_tray, &QSystemTrayIcon::messageClicked, this, [this] {
        showAndRaise();
        showPage(m_history);
    });
    updateTray();
    m_tray->show();
}

void MainWindow::updateTray()
{
    if (!m_tray)
        return;
    QStringList lines{QStringLiteral("kk-sip")};
    int online = 0;
    const QList<AccountConfig> &accounts = Settings::instance().accounts;
    for (const AccountConfig &a : accounts)
        if (m_engine->regState(a.id) == RegState::Online)
            ++online;
    lines << tr("Online: %1 of %2").arg(online).arg(accounts.size());
    if (m_engine->doNotDisturb())
        lines << tr("Do not disturb");
    if (m_missed > 0)
        lines << tr("Missed calls: %1").arg(m_missed);
    m_tray->setToolTip(lines.join(QLatin1Char('\n')));
    if (m_trayBadge != m_missed) {
        m_tray->setIcon(Icons::withBadge(Icons::app(), m_missed));
        m_trayBadge = m_missed;
    }
}

void MainWindow::showAndRaise()
{
    show();
    if (isMinimized())
        showNormal();
    raise();
    activateWindow();
    if (isShowing(m_history)) // the missed calls are in front of the user now
        setMissed(0);
}

void MainWindow::handleExternal(const QString &message)
{
    if (message.isEmpty()) // a second copy started minimized
        return;
    if (message.startsWith(QLatin1String("dial "))) {
        showAndRaise();
        dial(SipUri::fromLink(message.mid(5)));
    } else {
        showAndRaise();
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    Settings::instance().windowGeometry = saveGeometry();
    Settings::instance().save();
    // Close = hide, kk-sip keeps taking calls. Even without a tray icon: launching
    // kk-sip again brings the window back (SingleInstance).
    if (!m_quitting && Settings::instance().closeToTray) {
        hide();
        event->ignore();
        Settings &s = Settings::instance();
        if (m_tray && !s.trayHintShown) {
            m_tray->showMessage(QStringLiteral("kk-sip"),
                                tr("kk-sip keeps running in the tray and takes calls. To exit, use Quit in "
                                   "the tray icon's menu."),
                                Icons::app(), 8000);
            s.trayHintShown = true;
            s.save();
        }
        return;
    }
    if (quit())
        event->accept();
    else
        event->ignore();
}

bool MainWindow::quit()
{
    if (!m_engine->calls().isEmpty()
        && QMessageBox::question(this, tr("Quit"), tr("There are active calls. Hang up and quit?"))
            != QMessageBox::Yes)
        return false;
    m_quitting = true;
    if (isVisible())
        Settings::instance().windowGeometry = saveGeometry();
    Settings::instance().save();
    if (m_tray)
        m_tray->hide();
    BusyMarker::set(false);
    qApp->quit();
    return true;
}
