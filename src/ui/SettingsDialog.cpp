#include "ui/SettingsDialog.h"

#include "core/Autostart.h"
#include "core/MicrosipImport.h"
#include "core/WindowPlacement.h"
#include "sip/SipEngine.h"
#include "ui/AccountDialog.h"
#include "ui/Icons.h"
#include "ui/ListDelegate.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(SipEngine *engine, QWidget *parent)
    : QDialog(parent)
    , m_engine(engine)
    , m_accounts(Settings::instance().accounts)
{
    setWindowTitle(tr("Settings"));
    auto *layout = new QVBoxLayout(this);
    auto *tabs = new QTabWidget(this);
    tabs->addTab(createAccountsPage(), tr("Accounts"));
    tabs->addTab(createAudioPage(), tr("Audio"));
    tabs->addTab(createCodecsPage(), tr("Codecs"));
    tabs->addTab(createGeneralPage(), tr("General"));
    layout->addWidget(tabs);
    if (Settings::instance().anyLocked()) {
        auto *managed = new QLabel(tr("Some settings are set by your administrator."), this);
        managed->setWordWrap(true);
        managed->setObjectName(QStringLiteral("muted"));
        layout->addWidget(managed);
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(440, 420);
}

// Greys out the controls of a setting the administrator's policy sets.
static void lockIf(const char *key, std::initializer_list<QWidget *> widgets)
{
    if (!Settings::instance().isLocked(key))
        return;
    for (QWidget *w : widgets) {
        w->setEnabled(false);
        w->setToolTip(SettingsDialog::tr("Set by your administrator"));
    }
}

// --- Accounts ---------------------------------------------------------------

static QToolButton *toolButton(const QString &icon, const QString &text, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setIcon(Icons::get(icon));
    b->setText(text);
    b->setToolTip(text);
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return b;
}

QWidget *SettingsDialog::createAccountsPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QHBoxLayout(page);

    m_accountList = new QListWidget(page);
    m_accountList->setItemDelegate(new ListDelegate(m_accountList));
    m_accountList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(m_accountList, 1);

    auto *side = new QVBoxLayout;
    auto *add = toolButton(QStringLiteral("list-add"), tr("Add…"), page);
    auto *edit = toolButton(QStringLiteral("document-edit"), tr("Edit…"), page);
    auto *remove = m_remove = toolButton(QStringLiteral("list-remove"), tr("Remove"), page);
    auto *up = toolButton(QStringLiteral("go-up"), tr("Up"), page);
    auto *down = toolButton(QStringLiteral("go-down"), tr("Down"), page);
    auto *import = toolButton(QStringLiteral("document-import"), tr("From MicroSIP…"), page);
    import->setToolTip(tr("Import accounts from MicroSIP's microsip.ini"));
    for (QToolButton *b : {add, edit, remove, up, down})
        side->addWidget(b);
    side->addStretch(1);
    side->addWidget(import);
    layout->addLayout(side);

    connect(add, &QToolButton::clicked, this, &SettingsDialog::addAccount);
    connect(edit, &QToolButton::clicked, this, &SettingsDialog::editAccount);
    connect(remove, &QToolButton::clicked, this, &SettingsDialog::removeAccount);
    connect(up, &QToolButton::clicked, this, [this] { moveAccount(-1); });
    connect(down, &QToolButton::clicked, this, [this] { moveAccount(1); });
    connect(import, &QToolButton::clicked, this, &SettingsDialog::importMicrosip);
    connect(m_accountList, &QListWidget::itemActivated, this, &SettingsDialog::editAccount);
    // The administrator's accounts come back at the next start; they can only be turned off.
    connect(m_accountList, &QListWidget::currentRowChanged, this, [this](int row) {
        const bool managed = row >= 0 && row < m_accounts.size() && m_accounts.at(row).managed;
        m_remove->setEnabled(!managed);
        m_remove->setToolTip(managed ? tr("Set by your administrator") : tr("Remove"));
    });

    reloadAccounts();
    connect(m_engine, &SipEngine::regStateChanged, this, &SettingsDialog::reloadAccounts);
    return page;
}

void SettingsDialog::reloadAccounts()
{
    const int row = m_accountList->currentRow();
    m_accountList->clear();
    const Theme::Colors &tc = Theme::colors();
    for (const AccountConfig &a : std::as_const(m_accounts)) {
        auto *item = new QListWidgetItem(a.title());
        const RegState st = a.enabled ? m_engine->regState(a.id) : RegState::Disabled;
        QColor lamp = tc.muted;
        if (st == RegState::Online)
            lamp = tc.ok;
        else if (st == RegState::Registering)
            lamp = tc.warn;
        else if (st == RegState::Failed)
            lamp = tc.danger;
        item->setData(ListDelegate::HasLampSlotRole, true);
        item->setData(ListDelegate::LampRole, lamp);
        const QString status = a.enabled ? m_engine->regText(a.id)
                                         : (a.complete() ? tr("off") : tr("off, no password"));
        QString subtitle = a.user + QLatin1Char('@') + a.sipDomain() + QStringLiteral(" · ") + status;
        if (a.managed)
            subtitle += QStringLiteral(" · ") + tr("managed");
        item->setData(ListDelegate::SubtitleRole, subtitle);
        if (!a.enabled)
            item->setForeground(tc.muted);
        m_accountList->addItem(item);
    }
    m_accountList->setCurrentRow(qBound(0, row, int(m_accounts.size()) - 1));
}

void SettingsDialog::addAccount()
{
    AccountDialog dlg(AccountConfig{}, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    m_accounts.append(dlg.account());
    reloadAccounts();
    m_accountList->setCurrentRow(int(m_accounts.size()) - 1);
}

void SettingsDialog::editAccount()
{
    const int row = m_accountList->currentRow();
    if (row < 0 || row >= m_accounts.size())
        return;
    AccountDialog dlg(m_accounts.at(row), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    m_accounts[row] = dlg.account();
    reloadAccounts();
}

void SettingsDialog::removeAccount()
{
    const int row = m_accountList->currentRow();
    if (row < 0 || row >= m_accounts.size() || m_accounts.at(row).managed)
        return;
    if (QMessageBox::question(this, tr("Remove account"), tr("Remove account %1?").arg(m_accounts.at(row).title()))
        != QMessageBox::Yes)
        return;
    m_accounts.removeAt(row);
    reloadAccounts();
}

void SettingsDialog::moveAccount(int delta)
{
    const int row = m_accountList->currentRow();
    const int to = row + delta;
    if (row < 0 || to < 0 || to >= m_accounts.size())
        return;
    m_accounts.move(row, to);
    reloadAccounts();
    m_accountList->setCurrentRow(to);
}

void SettingsDialog::importMicrosip()
{
    // Installed MicroSIP on Windows keeps its settings in %APPDATA%\MicroSIP.
    QString start;
#ifdef Q_OS_WIN
    const QString appData = qEnvironmentVariable("APPDATA") + QStringLiteral("/MicroSIP");
    if (QFileInfo::exists(appData))
        start = appData;
#endif
    const QString path = QFileDialog::getOpenFileName(this, tr("MicroSIP settings"), start,
                                                      tr("microsip.ini (*.ini);;All files (*)"));
    if (path.isEmpty())
        return;
    QString error;
    const QList<AccountConfig> found = MicrosipImport::readAccounts(path, &error);
    if (found.isEmpty()) {
        QMessageBox::warning(this, tr("Import"), error);
        return;
    }
    const int added = MicrosipImport::mergeAccounts(m_accounts, found);
    reloadAccounts();
    QMessageBox::information(this, tr("Import"),
                             tr("Imported %1 account(s). MicroSIP keeps passwords encrypted with a Windows key, "
                                "so the accounts are disabled until you enter a password with Edit.").arg(added));
}

// --- Audio ------------------------------------------------------------------

QWidget *SettingsDialog::createAudioPage()
{
    const Settings &s = Settings::instance();
    auto *page = new QWidget(this);
    auto *form = new QFormLayout(page);

    m_capture = new QComboBox(page);
    m_playback = new QComboBox(page);
    m_capture->addItem(tr("System default"), QString());
    m_playback->addItem(tr("System default"), QString());
    const QList<AudioDevice> devices = m_engine->audioDevices();
    for (const AudioDevice &d : devices) {
        const QString label = d.displayName.isEmpty() ? d.name : d.displayName;
        if (d.input)
            m_capture->addItem(label, d.key);
        if (d.output)
            m_playback->addItem(label, d.key);
    }
    m_capture->setCurrentIndex(qMax(0, m_capture->findData(s.captureDevice)));
    m_playback->setCurrentIndex(qMax(0, m_playback->findData(s.playbackDevice)));
    for (QComboBox *box : {m_capture, m_playback}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(20);
    }
    form->addRow(tr("Microphone:"), m_capture);
    form->addRow(tr("Speaker:"), m_playback);

    auto *ringRow = new QHBoxLayout;
    m_ringtone = new QLineEdit(s.ringtoneFile, page);
    m_ringtone->setPlaceholderText(tr("built-in tone"));
    m_ringtone->setClearButtonEnabled(true);
    auto *browse = new QToolButton(page);
    browse->setText(QStringLiteral("…"));
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Ringtone"), QString(), tr("WAV files (*.wav)"));
        if (!f.isEmpty())
            m_ringtone->setText(f);
    });
    ringRow->addWidget(m_ringtone, 1);
    ringRow->addWidget(browse);
    form->addRow(tr("Ringtone:"), ringRow);

#if defined(Q_OS_WIN)
    auto *hint = new QLabel(tr("“System default” follows the default devices in Windows sound settings."), page);
#elif defined(Q_OS_MACOS)
    auto *hint = new QLabel(tr("“System default” uses the input and output chosen in macOS Sound settings."), page);
#else
    auto *hint = new QLabel(tr("“System default” follows the PipeWire/PulseAudio default device."), page);
#endif
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("muted"));
    form->addRow(hint);
    Theme::tidyForm(form);
    return page;
}

// --- Codecs -----------------------------------------------------------------

QWidget *SettingsDialog::createCodecsPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QHBoxLayout(page);
    m_codecList = new QListWidget(page);
    m_codecList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(m_codecList, 1);

    // Saved order first, then whatever else PJSIP offers with its default state.
    const QList<CodecSetting> &saved = Settings::instance().codecs;
    const QList<CodecEntry> available = m_engine->codecs();
    QStringList seen;
    auto addItem = [this](const QString &id, bool on) {
        auto *item = new QListWidgetItem(id, m_codecList);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        item->setSizeHint(QSize(0, 28));
    };
    for (const CodecSetting &c : saved) {
        if (std::any_of(available.cbegin(), available.cend(), [&](const CodecEntry &e) { return e.id == c.id; })) {
            addItem(c.id, c.enabled);
            seen << c.id;
        }
    }
    for (const CodecEntry &e : available)
        if (!seen.contains(e.id))
            addItem(e.id, e.priority > 0);

    auto *side = new QVBoxLayout;
    auto *up = toolButton(QStringLiteral("go-up"), tr("Up"), page);
    auto *down = toolButton(QStringLiteral("go-down"), tr("Down"), page);
    side->addWidget(up);
    side->addWidget(down);
    side->addStretch(1);
    layout->addLayout(side);
    connect(up, &QToolButton::clicked, this, [this] { moveCodec(-1); });
    connect(down, &QToolButton::clicked, this, [this] { moveCodec(1); });
    lockIf("codecs", {m_codecList, up, down});
    return page;
}

void SettingsDialog::moveCodec(int delta)
{
    const int row = m_codecList->currentRow();
    const int to = row + delta;
    if (row < 0 || to < 0 || to >= m_codecList->count())
        return;
    QListWidgetItem *item = m_codecList->takeItem(row);
    m_codecList->insertItem(to, item);
    m_codecList->setCurrentRow(to);
}

// --- General ----------------------------------------------------------------

QWidget *SettingsDialog::createGeneralPage()
{
    const Settings &s = Settings::instance();
    auto *page = new QWidget(this);
    auto *form = new QFormLayout(page);
    m_closeToTray = new QCheckBox(tr("Closing the window keeps kk-sip in the tray"), page);
    m_closeToTray->setChecked(s.closeToTray);
    m_autostart = new QCheckBox(tr("Start with the system"), page);
    m_autostart->setChecked(s.isLocked("autostart") ? s.autostart : Autostart::isEnabled());
    m_startHidden = new QCheckBox(tr("…straight to the tray, without the window"), page);
    m_startHidden->setChecked(s.startHidden);
    m_startHidden->setEnabled(m_autostart->isChecked());
    m_startHidden->setContentsMargins(22, 0, 0, 0);
    connect(m_autostart, &QCheckBox::toggled, m_startHidden, &QWidget::setEnabled);
    m_checkUpdates = new QCheckBox(tr("Check GitHub for new versions"), page);
    m_checkUpdates->setToolTip(tr("Once a day. kk-sip only tells you about a new version, it never installs anything."));
    m_checkUpdates->setChecked(s.checkUpdates);
    m_debugLog = new QCheckBox(tr("Write SIP debug log (restart needed)"), page);
    m_debugLog->setChecked(s.debugLog);
    m_sipPort = new QSpinBox(page);
    m_sipPort->setRange(0, 65535);
    m_sipPort->setSpecialValueText(tr("random"));
    m_sipPort->setValue(s.sipPort);
    m_theme = new QComboBox(page);
    m_theme->addItem(tr("Follow system"), QStringLiteral("system"));
    m_theme->addItem(tr("Light"), QStringLiteral("light"));
    m_theme->addItem(tr("Dark"), QStringLiteral("dark"));
    m_theme->setCurrentIndex(qMax(0, m_theme->findData(s.theme)));
    form->addRow(tr("Theme:"), m_theme);
    // Language names stay in their own language so anyone can find theirs.
    m_language = new QComboBox(page);
    m_language->addItem(tr("Follow system"), QString());
    m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    m_language->addItem(QStringLiteral("Українська"), QStringLiteral("uk"));
    m_language->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    m_language->setCurrentIndex(qMax(0, m_language->findData(s.language)));
    m_language->setToolTip(tr("Applies after a restart"));
    form->addRow(tr("Language:"), m_language);
    m_systemFrame = new QCheckBox(tr("System window frame (restart needed)"), page);
    m_systemFrame->setChecked(s.systemFrame);
    form->addRow(m_systemFrame);
    m_rememberPosition = new QCheckBox(tr("Remember window position"), page);
    m_rememberPosition->setChecked(s.rememberPosition);
    if (WindowPlacement::usesKWinRule())
        m_rememberPosition->setToolTip(tr("On KDE Wayland this adds a KWin window rule for kk-sip."));
    form->addRow(m_rememberPosition);
    form->addRow(m_closeToTray);
    form->addRow(m_autostart);
    form->addRow(m_startHidden);
    form->addRow(m_checkUpdates);
    form->addRow(m_debugLog);
    form->addRow(tr("Local SIP port (restart needed):"), m_sipPort);
    lockIf("closeToTray", {m_closeToTray});
    lockIf("autostart", {m_autostart, m_startHidden});
    lockIf("checkUpdates", {m_checkUpdates});
    lockIf("language", {m_language});
    lockIf("sipPort", {m_sipPort});
    Theme::tidyForm(form);
    return page;
}

void SettingsDialog::commit()
{
    Settings &s = Settings::instance();
    s.accounts = m_accounts;
    s.captureDevice = m_capture->currentData().toString();
    s.playbackDevice = m_playback->currentData().toString();
    s.ringtoneFile = m_ringtone->text().trimmed();
    if (!s.isLocked("codecs")) {
        s.codecs.clear();
        for (int i = 0; i < m_codecList->count(); ++i) {
            QListWidgetItem *item = m_codecList->item(i);
            s.codecs.append({item->text(), item->checkState() == Qt::Checked});
        }
    }
    s.closeToTray = m_closeToTray->isChecked();
    s.startHidden = m_startHidden->isChecked();
    s.debugLog = m_debugLog->isChecked();
    s.checkUpdates = m_checkUpdates->isChecked();
    s.systemFrame = m_systemFrame->isChecked();
    if (s.rememberPosition != m_rememberPosition->isChecked()) {
        s.rememberPosition = m_rememberPosition->isChecked();
        if (WindowPlacement::usesKWinRule())
            WindowPlacement::setKWinRule(s.rememberPosition, parentWidget() ? parentWidget()->size() : MainWindow::CompactSize);
    }
    if (s.language != m_language->currentData().toString()) {
        s.language = m_language->currentData().toString();
        QMessageBox::information(this, tr("Language"), tr("The new language applies after kk-sip restarts."));
    }
    if (s.theme != m_theme->currentData().toString()) {
        s.theme = m_theme->currentData().toString();
        Theme::apply(Theme::modeFromString(s.theme));
    }
    if (!s.isLocked("autostart"))
        Autostart::setEnabled(m_autostart->isChecked(), s.startHidden);
    s.sipPort = m_sipPort->value();
    s.save();
}
