#include "MainWindow.h"

#include "AudioOutput.h"
#include "DetailsPanel.h"
#include "LayoutDialog.h"
#include "ServiceFinder.h"
#include "SettingsDialog.h"
#include "StreamDialog.h"
#include "StreamPanel.h"
#include "Theme.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QSlider>
#include <QStatusBar>
#include <QTableView>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

using Theme::Glyph;

// ---- WallWindow -------------------------------------------------------------------------

WallWindow::WallWindow(Wall *wall, QWidget *mainWindow) : QWidget(mainWindow, Qt::Window), wall_(wall)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(wall);
    const QRect g = wall->config().geometry;
    if (g.isValid() && QGuiApplication::screenAt(g.center()))
        setGeometry(g);
    else
        resize(960, 540);
}

void WallWindow::toggleFullScreen(QScreen *screen)
{
    if (isFullScreen() && !screen) {
        showNormal();
        return;
    }
    if (screen) {
        showNormal();
        setGeometry(QRect(screen->geometry().topLeft() + QPoint(40, 40), size().boundedTo(screen->geometry().size() - QSize(80, 80))));
    }
    showFullScreen();
}

void WallWindow::store()
{
    wall_->config().geometry = isFullScreen() ? normalGeometry() : geometry();
    if (isFullScreen() && screen() && !screen()->geometry().contains(wall_->config().geometry.center()))
        wall_->config().geometry = screen()->geometry().adjusted(40, 40, -40, -40);
    wall_->config().fullScreen = isFullScreen();
}

void WallWindow::closeEvent(QCloseEvent *event)
{
    event->accept();
    emit closed();
}

bool WallWindow::event(QEvent *event)
{
    if (event->type() == QEvent::WindowActivate)
        emit activated();
    return QWidget::event(event);
}

// ---- MainWindow -------------------------------------------------------------------------

MainWindow::MainWindow(const AppSettings &settings)
    : settings_(settings), notifier_(&monitor_), web_(&monitor_, [this](int index) { return grabWall(index); }), wall_(new Wall(&monitor_, &display_)),
      activeWall_(wall_)
{
    setWindowTitle(QStringLiteral("Multi Stream Monitor"));
    setCentralWidget(wall_);
    setAcceptDrops(true);
    setDockNestingEnabled(true);
    resize(1440, 860);
    statusLabel_ = new QLabel;
    alarmLabel_ = new QLabel;
    statusBar()->addWidget(statusLabel_, 1);
    statusBar()->addPermanentWidget(alarmLabel_);
    createDocks();
    createActions();

    connectWall(wall_);
    connect(&monitor_, &Monitor::ticked, this, &MainWindow::updateStatus);
    connect(&monitor_, &Monitor::logged, this, &MainWindow::logged);
    connect(&monitor_, &Monitor::listeningChanged, this, &MainWindow::updateActions);
    connect(&monitor_, &Monitor::streamsChanged, this, [this] {
        updateActions();
        changed();
    });
    connect(&monitor_, &Monitor::snapshotSaved, this, [this](const QString &path, bool ok) {
        message(ok ? tr("Saved %1").arg(QDir::toNativeSeparators(path)) : tr("The picture could not be saved"));
    });
    connect(&notifier_, &Notifier::failed, this, [this](const QString &text) { monitor_.note({}, msm::Severity::Warning, text); });
    saveTimer_.setSingleShot(true);
    connect(&saveTimer_, &QTimer::timeout, this, &MainWindow::save);

    applySettings();
    const QSettings state(QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("window.ini")), QSettings::IniFormat);
    restoreGeometry(state.value(QStringLiteral("geometry")).toByteArray());
    restoreState(state.value(QStringLiteral("state")).toByteArray());
    volume_->setValue(state.value(QStringLiteral("volume"), 80).toInt());
    updateActions();
}

MainWindow::~MainWindow()
{
    // The walls and panels use the monitor, which is a member and goes before the child widgets
    monitor_.disconnect(this);
    qDeleteAll(findChildren<WallWindow *>()); // also those that were closed just now
    windows_.clear();
    delete streamDock_;
    delete detailsDock_;
    delete takeCentralWidget();
    monitor_.clear();
}

void MainWindow::createDocks()
{
    streamPanel_ = new StreamPanel(&monitor_);
    detailsPanel_ = new DetailsPanel(&monitor_);
    eventView_ = new QTableView;
    eventView_->setModel(&log_);
    eventView_->setSelectionBehavior(QAbstractItemView::SelectRows);
    eventView_->setShowGrid(false);
    eventView_->setAlternatingRowColors(true);
    eventView_->verticalHeader()->hide();
    eventView_->verticalHeader()->setDefaultSectionSize(23);
    eventView_->horizontalHeader()->setSectionResizeMode(EventLog::Text, QHeaderView::Stretch);
    eventView_->setColumnWidth(EventLog::Time, 120);
    eventView_->setColumnWidth(EventLog::StreamName, 190);
    eventView_->setColumnWidth(EventLog::SeverityName, 90);
    eventView_->setColumnWidth(EventLog::Duration, 80);
    connect(eventView_, &QTableView::doubleClicked, this, [this](const QModelIndex &index) {
        const QString id = log_.at(index.row()).streamId;
        for (int i = 0; i < activeWall_->config().places.size(); ++i)
            if (activeWall_->place(i) == id) {
                activeWall_->setPage(i / int(activeWall_->config().layout.cells.size()));
                activeWall_->select(i);
            }
    });

    const auto dock = [&](const QString &title, const char *name, QWidget *widget, Qt::DockWidgetArea area) {
        auto *d = new QDockWidget(title, this);
        d->setObjectName(QLatin1String(name));
        d->setWidget(widget);
        addDockWidget(area, d);
        return d;
    };
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    streamDock_ = dock(tr("Streams"), "streams", streamPanel_, Qt::LeftDockWidgetArea);
    detailsDock_ = dock(tr("Details"), "details", detailsPanel_, Qt::RightDockWidgetArea);
    eventDock_ = dock(tr("Events"), "events", eventView_, Qt::BottomDockWidgetArea);
    resizeDocks({streamDock_, detailsDock_}, {280, 360}, Qt::Horizontal);
    resizeDocks({eventDock_}, {150}, Qt::Vertical);

    connect(streamPanel_, &StreamPanel::selectionChanged, this, [this](const QString &id) {
        detailsPanel_->show(id);
        for (int i = 0; i < activeWall_->config().places.size(); ++i) // mark it, when it is on the wall
            if (activeWall_->place(i) == id && i / activeWall_->config().layout.cells.size() == activeWall_->config().page) {
                QWidget *focus = QApplication::focusWidget();
                activeWall_->select(i);
                if (focus)
                    focus->setFocus();
                return;
            }
        updateActions();
    });
    connect(streamPanel_, &StreamPanel::activated, this, [this](const QString &id) {
        const qsizetype index = activeWall_->config().places.indexOf(id);
        if (index < 0)
            activeWall_->add(id);
        else
            activeWall_->zoom(int(index));
    });
    connect(streamPanel_, &StreamPanel::menuRequested, this, [this](const QPoint &position) {
        QMenu menu;
        const QStringList ids = streamPanel_->selected();
        menu.addAction(tr("Add stream…"), this, &MainWindow::addStreams);
        if (!ids.isEmpty()) {
            menu.addSeparator();
            menu.addAction(tr("Show on the wall"), this, [this, ids] {
                for (const QString &id : ids)
                    if (!activeWall_->config().places.contains(id))
                        activeWall_->add(id);
            });
            const auto all = [this, ids](bool on) {
                for (const QString &id : ids)
                    monitor_.setEnabled(id, on);
            };
            menu.addAction(Theme::icon(Glyph::Play), tr("Start"), this, [all] { all(true); });
            menu.addAction(Theme::icon(Glyph::Stop), tr("Stop"), this, [all] { all(false); });
            menu.addAction(tr("Acknowledge alarms"), this, [this, ids] {
                for (const QString &id : ids)
                    monitor_.acknowledge(id);
            });
            menu.addSeparator();
            if (ids.size() == 1)
                menu.addAction(tr("Properties…"), this, &MainWindow::editStream);
            menu.addAction(tr("Delete…"), this, &MainWindow::deleteStreams);
        }
        menu.exec(position);
    });
}

QAction *MainWindow::action(const QString &text, const QKeySequence &key, std::function<void()> run, int glyph)
{
    auto *a = new QAction(text, this);
    a->setShortcut(key);
    if (glyph >= 0)
        a->setIcon(Theme::icon(Glyph(glyph)));
    connect(a, &QAction::triggered, this, [run = std::move(run)] { run(); });
    addAction(a); // works without the menu bar, too
    return a;
}

QAction *MainWindow::overlayAction(const QString &text, bool DisplaySettings::*member, const QKeySequence &key)
{
    auto *a = new QAction(text, this);
    a->setCheckable(true);
    a->setShortcut(key);
    addAction(a);
    connect(a, &QAction::toggled, this, [this, member](bool on) {
        if (display_.*member == on)
            return;
        display_.*member = on;
        applySettings();
        changed();
    });
    overlayActions_.emplace_back(a, member);
    return a;
}

void MainWindow::createActions()
{
    const auto stream = [this](void (Monitor::*what)(const QString &)) {
        return [this, what] {
            if (const QString id = currentStream(); !id.isEmpty())
                (monitor_.*what)(id);
        };
    };

    // Workspace
    QMenu *menu = menuBar()->addMenu(tr("&Workspace"));
    auto *add = action(tr("Add stream…"), Qt::CTRL | Qt::Key_T, [this] { addStreams(); }, int(Glyph::Add));
    auto *files = action(tr("Add files or playlist…"), Qt::CTRL | Qt::SHIFT | Qt::Key_T, [this] { addFiles(); }, int(Glyph::AddFolder));
    menu->addActions({add, files});
    menu->addSeparator();
    menu->addAction(action(tr("New"), QKeySequence::New, [this] { newWorkspace(); }));
    menu->addAction(action(tr("Open…"), QKeySequence::Open, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Open workspace"), path_, tr("Workspaces (*.json);;All files (*)"));
        if (!path.isEmpty())
            open({path}, false);
    }, int(Glyph::Open)));
    menu->addAction(action(tr("Save"), QKeySequence::Save, [this] {
        if (path_.isEmpty())
            return saveAs();
        QString error;
        if (workspace().save(path_, error))
            message(tr("Saved %1").arg(QDir::toNativeSeparators(path_)));
        else
            QMessageBox::warning(this, tr("Save workspace"), error);
    }, int(Glyph::Save)));
    menu->addAction(action(tr("Save as…"), QKeySequence::SaveAs, [this] { saveAs(); }));
    menu->addSeparator();
    menu->addAction(action(tr("Settings…"), Qt::CTRL | Qt::Key_Comma, [this] { showSettings(); }, int(Glyph::Settings)));
    menu->addSeparator();
    menu->addAction(action(tr("Quit"), Qt::CTRL | Qt::Key_Q, [this] { close(); }));

    // Stream
    menu = menuBar()->addMenu(tr("&Stream"));
    zoom_ = action(tr("Enlarge"), Qt::Key_Return, [this] { activeWall_->zoom(activeWall_->zoomed() < 0 ? activeWall_->selected() : -1); });
    listen_ = action(tr("Listen"), Qt::Key_M, [this] {
        const QString id = currentStream();
        monitor_.listen(monitor_.listening() == id ? QString() : id);
    }, int(Glyph::Speaker));
    listen_->setCheckable(true);
    trackMenu_ = new QMenu(tr("Audio track"), this);
    connect(trackMenu_, &QMenu::aboutToShow, this, &MainWindow::fillTrackMenu);
    startStop_ = action(tr("Stop"), Qt::Key_Space, [this] {
        if (const Stream *s = monitor_.stream(currentStream()))
            monitor_.setEnabled(s->config.id, !s->config.enabled);
    }, int(Glyph::Stop));
    record_ = action(tr("Record"), Qt::Key_R, [this] { toggleRecording(); }, int(Glyph::Record));
    record_->setCheckable(true);
    snapshot_ = action(tr("Save picture"), Qt::Key_P, [this] { saveSnapshot(); }, int(Glyph::Camera));
    acknowledge_ = action(tr("Acknowledge alarms"), Qt::Key_A, [this] { if (const QString id = currentStream(); !id.isEmpty()) monitor_.acknowledge(id); }, int(Glyph::Check));
    reset_ = action(tr("Reset counters"), {}, stream(&Monitor::resetCounters));
    edit_ = action(tr("Properties…"), Qt::Key_F2, [this] { editStream(); }, int(Glyph::Edit));
    clear_ = action(tr("Remove from the wall"), Qt::Key_Delete, [this] { activeWall_->setPlace(activeWall_->selected(), {}); });
    delete_ = action(tr("Delete…"), Qt::SHIFT | Qt::Key_Delete, [this] { deleteStreams(); }, int(Glyph::Remove));
    const auto fillStreamMenu = [this](QMenu *m) {
        m->addActions({zoom_, listen_});
        m->addMenu(trackMenu_);
        m->addSeparator();
        m->addActions({startStop_, record_, snapshot_});
        m->addSeparator();
        m->addActions({acknowledge_, reset_, edit_});
        m->addSeparator();
        m->addActions({clear_, delete_});
    };
    fillStreamMenu(menu);
    tileMenu_ = new QMenu(this);
    fillStreamMenu(tileMenu_);

    // Wall
    menu = menuBar()->addMenu(tr("W&all"));
    layoutMenu_ = menu->addMenu(Theme::icon(Glyph::Grid), tr("Layout"));
    for (const Layout &l : Layout::presets())
        layoutMenu_->addAction(layoutIcon(l), l.name, this, [this, l] { activeWall_->setLayout(l); });
    layoutMenu_->addSeparator();
    layoutMenu_->addAction(action(tr("Edit layout…"), Qt::CTRL | Qt::Key_L, [this] { editLayout(); }));
    menu->addAction(action(tr("Fit to all streams"), Qt::CTRL | Qt::Key_F, [this] {
        int places = int(monitor_.streams().size());
        for (const QString &p : activeWall_->config().places)
            places += p.startsWith(QLatin1Char('@'));
        activeWall_->setLayout(Layout::forCount(places));
        activeWall_->fill();
    }));
    menu->addSeparator();
    previousPage_ = action(tr("Previous page"), Qt::Key_PageUp, [this] { activeWall_->setPage(activeWall_->config().page - 1); }, int(Glyph::Previous));
    nextPage_ = action(tr("Next page"), Qt::Key_PageDown, [this] { activeWall_->setPage(activeWall_->config().page + 1); }, int(Glyph::Next));
    menu->addActions({previousPage_, nextPage_});
    QMenu *cycle = menu->addMenu(Theme::icon(Glyph::Cycle), tr("Change pages"));
    auto *cycleGroup = new QActionGroup(this);
    for (const int seconds : {0, 5, 10, 15, 30, 60, 120}) {
        QAction *a = cycle->addAction(seconds ? tr("Every %1 seconds").arg(seconds) : tr("By hand"), this, [this, seconds] { activeWall_->setCycle(seconds); });
        a->setCheckable(true);
        a->setData(seconds);
        cycleGroup->addAction(a);
        cycleActions_.append(a);
    }
    menu->addSeparator();
    menu->addAction(action(tr("New wall window"), Qt::CTRL | Qt::SHIFT | Qt::Key_N, [this] {
        WallConfig config;
        config.layout = Layout::grid(2, 2);
        addWallWindow(config);
        changed();
    }, int(Glyph::Wall)));
    fullScreen_ = action(tr("Full screen"), Qt::Key_F11, [this] { toggleFullScreen(); }, int(Glyph::FullScreen));
    menu->addAction(fullScreen_);
    QMenu *screens = menu->addMenu(tr("Full screen on"));
    connect(screens, &QMenu::aboutToShow, this, [this, screens] { fillScreenMenu(screens); });
    action({}, Qt::Key_Escape, [this] {
        if (activeWall_->zoomed() >= 0)
            activeWall_->zoom(-1);
        else if (activeWall_->window()->isFullScreen())
            toggleFullScreen();
    });
    for (const auto &[key, dx, dy] : {std::tuple(Qt::Key_Left, -1, 0), std::tuple(Qt::Key_Right, 1, 0), std::tuple(Qt::Key_Up, 0, -1), std::tuple(Qt::Key_Down, 0, 1)}) {
        QAction *a = action({}, key, [this, dx = dx, dy = dy] { activeWall_->moveSelection(dx, dy); });
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut); // lists need these keys themselves
        removeAction(a);
        wall_->addAction(a);
    }

    // View
    menu = menuBar()->addMenu(tr("&View"));
    menu->addAction(overlayAction(tr("Names"), &DisplaySettings::names, Qt::CTRL | Qt::Key_1));
    menu->addAction(overlayAction(tr("Format and bit rate"), &DisplaySettings::info, Qt::CTRL | Qt::Key_2));
    menu->addAction(overlayAction(tr("Level meters"), &DisplaySettings::meters, Qt::CTRL | Qt::Key_3));
    menu->addAction(overlayAction(tr("Alarms"), &DisplaySettings::alarms, Qt::CTRL | Qt::Key_4));
    menu->addAction(overlayAction(tr("Subtitles"), &DisplaySettings::subtitles, Qt::CTRL | Qt::Key_5));
    menu->addAction(overlayAction(tr("Programme guide"), &DisplaySettings::guide, Qt::CTRL | Qt::Key_6));
    menu->addAction(overlayAction(tr("Safe areas"), &DisplaySettings::safeArea, Qt::CTRL | Qt::Key_7));
    menu->addSeparator();
    menu->addActions({streamDock_->toggleViewAction(), detailsDock_->toggleViewAction(), eventDock_->toggleViewAction()});

    // Alarms
    menu = menuBar()->addMenu(tr("A&larms"));
    acknowledgeAll_ = action(tr("Acknowledge all"), Qt::CTRL | Qt::Key_A, [this] { monitor_.acknowledge(); }, int(Glyph::Check));
    menu->addAction(acknowledgeAll_);
    silence_ = new QAction(Theme::icon(Glyph::Bell), tr("Alarm sound"), this);
    silence_->setCheckable(true);
    silence_->setChecked(true);
    connect(silence_, &QAction::toggled, this, [this](bool on) {
        silence_->setIcon(Theme::icon(on ? Glyph::Bell : Glyph::BellOff));
        notifier_.setSilenced(!on);
    });
    menu->addAction(silence_);
    menu->addSeparator();
    menu->addAction(tr("Export events…"), this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export events"), QStringLiteral("events.csv"), tr("CSV files (*.csv)"));
        QString error;
        if (!path.isEmpty() && !log_.exportTo(path, error))
            QMessageBox::warning(this, tr("Export events"), error);
    });
    menu->addAction(tr("Open the folder with event files"), this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("logs"))));
    });
    menu->addAction(tr("Clear the list"), &log_, &EventLog::clear);
    menu = menuBar()->addMenu(tr("&Help"));
    menu->addAction(tr("About"), this, &MainWindow::about);

    // Tool bar
    toolBar_ = addToolBar(tr("Tools"));
    toolBar_->setObjectName(QStringLiteral("tools"));
    toolBar_->setMovable(false);
    toolBar_->setIconSize({20, 20});
    toolBar_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    const auto shown = [&](QAction *a) { // icon with its name
        toolBar_->addAction(a);
        if (auto *button = qobject_cast<QToolButton *>(toolBar_->widgetForAction(a)))
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    };
    shown(add);
    auto *layoutButton = new QToolButton;
    layoutButton->setText(tr("Layout"));
    layoutButton->setIcon(Theme::icon(Glyph::Grid));
    layoutButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    layoutButton->setPopupMode(QToolButton::InstantPopup);
    layoutButton->setMenu(layoutMenu_);
    toolBar_->addWidget(layoutButton);
    toolBar_->addSeparator();
    toolBar_->addAction(previousPage_);
    pageLabel_ = new QLabel;
    toolBar_->addWidget(pageLabel_);
    toolBar_->addAction(nextPage_);
    toolBar_->addSeparator();
    toolBar_->addActions({startStop_, record_, snapshot_});
    toolBar_->addSeparator();
    toolBar_->addAction(listen_);
    volume_ = new QSlider(Qt::Horizontal);
    volume_->setRange(0, 100);
    volume_->setFixedWidth(100);
    volume_->setToolTip(tr("Volume"));
    connect(volume_, &QSlider::valueChanged, this, [this](int v) { monitor_.audio().setVolume(float(v * v) / 10000); });
    toolBar_->addWidget(volume_);
    auto *space = new QWidget;
    space->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolBar_->addWidget(space);
    shown(acknowledgeAll_);
    toolBar_->addAction(silence_);
    toolBar_->addAction(fullScreen_);
}

QString MainWindow::currentStream() const
{
    // The list has the keyboard: what is selected there. Otherwise the tile.
    if (streamPanel_->isAncestorOf(QApplication::focusWidget()))
        if (const QStringList ids = streamPanel_->selected(); !ids.isEmpty())
            return ids.first();
    return activeWall_->selectedStream();
}

void MainWindow::updateActions()
{
    const QString id = currentStream();
    const Stream *s = monitor_.stream(id);
    for (QAction *a : {listen_, startStop_, record_, snapshot_, acknowledge_, reset_, edit_, delete_})
        a->setEnabled(s);
    zoom_->setEnabled(!activeWall_->place(activeWall_->selected()).isEmpty());
    zoom_->setText(activeWall_->zoomed() < 0 ? tr("Enlarge") : tr("Back to all tiles"));
    clear_->setEnabled(!activeWall_->place(activeWall_->selected()).isEmpty());
    listen_->setChecked(s && monitor_.listening() == id);
    startStop_->setText(s && !s->config.enabled ? tr("Start") : tr("Stop"));
    startStop_->setIcon(Theme::icon(s && !s->config.enabled ? Glyph::Play : Glyph::Stop));
    record_->setChecked(s && s->channel && s->channel->recordedBytes() >= 0);
    trackMenu_->setEnabled(s && s->stats.audio.size() > 1);
    const int pages = activeWall_->pages();
    previousPage_->setEnabled(pages > 1);
    nextPage_->setEnabled(pages > 1);
    pageLabel_->setText(tr("Page %1 of %2").arg(activeWall_->config().page + 1).arg(pages));
    for (QAction *a : std::as_const(cycleActions_))
        a->setChecked(a->data().toInt() == activeWall_->config().cycleSeconds);
    if (s && streamPanel_->selected().size() <= 1 && !streamPanel_->isAncestorOf(QApplication::focusWidget()))
        streamPanel_->select(id);
    detailsPanel_->show(id);
}

void MainWindow::updateStatus()
{
    const int alarms = monitor_.alarmCount();
    double total = 0;
    int running = 0;
    std::vector<const msm::Source *> sources;
    for (const auto &s : monitor_.streams()) {
        running += s->source != nullptr;
        if (s->source && std::find(sources.begin(), sources.end(), s->source.get()) == sources.end()) {
            sources.push_back(s->source.get());
            total += s->status.kbps;
        }
    }
    const QString text = tr("%1 streams, %2 running, %3 received").arg(monitor_.streams().size()).arg(running).arg(formatRate(total));
    if (statusLabel_->text() != text)
        statusLabel_->setText(text);
    const QString alarmText = !alarms ? tr("No alarms") : alarms == 1 ? tr("1 stream with alarms") : tr("%1 streams with alarms").arg(alarms);
    if (alarmLabel_->text() != alarmText) {
        alarmLabel_->setText(alarmText);
        alarmLabel_->setStyleSheet(alarms ? QStringLiteral("QLabel { background: #dc3c3d; color: white; padding: 2px 10px; }") : QStringLiteral("QLabel { padding: 2px 10px; }"));
    }
    acknowledgeAll_->setEnabled(monitor_.unacknowledged(msm::Severity::Info));
}

void MainWindow::applySettings()
{
    settings_.save();
    log_.setDirectory(settings_.logFiles ? QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("logs")) : QString());
    notifier_.setSettings(settings_);
    AppSettings::Web web = settings_.web;
    if (webPort_)
        web = {true, webPort_, false, {}};
    if (const QString error = web_.setSettings(web); !error.isEmpty())
        monitor_.note({}, msm::Severity::Warning, tr("Web view: %1").arg(error));
    monitor_.setDecoding(decoding_, display_.subtitles);
    for (const auto &[action, member] : overlayActions_)
        action->setChecked(display_.*member);
    wall_->updateViews();
    for (const WallWindow *w : std::as_const(windows_))
        w->wall()->updateViews();
}

void MainWindow::logged(const LogEvent &event)
{
    log_.append(event);
    if (settings_.alarmPictures && event.kind == LogEvent::Kind::Raised)
        if (const Stream *s = monitor_.stream(event.streamId); s && s->stats.lastPicture)
            monitor_.saveSnapshot(event.streamId, filePath(event.streamId, event.alarm + QStringLiteral(".jpg")));
}

void MainWindow::message(const QString &text)
{
    statusBar()->showMessage(text, 5000);
}

// ---- Workspace --------------------------------------------------------------------------

Workspace MainWindow::workspace() const
{
    Workspace w;
    for (const auto &s : monitor_.streams())
        w.streams.append(s->config);
    w.walls = {wall_->config()};
    for (WallWindow *window : windows_) {
        window->store();
        w.walls.append(window->wall()->config());
    }
    w.display = display_;
    w.decoding = decoding_;
    w.rules = monitor_.rules();
    return w;
}

void MainWindow::setWorkspace(const Workspace &workspace)
{
    loading_ = true;
    activeWall_ = wall_;
    qDeleteAll(windows_);
    windows_.clear();
    wall_->setConfig({});
    monitor_.clear();
    display_ = workspace.display;
    decoding_ = workspace.decoding;
    monitor_.setRules(workspace.rules);
    applySettings();
    for (const StreamConfig &s : workspace.streams)
        monitor_.add(s);
    wall_->setConfig(workspace.walls.first());
    wall_->removeUnknown();
    for (qsizetype i = 1; i < workspace.walls.size(); ++i)
        addWallWindow(workspace.walls[i])->wall()->removeUnknown();
    loading_ = false;
    updateActions();
}

static QString lastWorkspace()
{
    return QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("last.json"));
}

bool MainWindow::restore()
{
    Workspace w;
    QString error;
    if (!QFileInfo::exists(lastWorkspace()))
        return false;
    if (!Workspace::load(lastWorkspace(), w, error)) {
        // It would be overwritten soon
        QFile::rename(lastWorkspace(), lastWorkspace() + QStringLiteral(".damaged"));
        monitor_.note({}, msm::Severity::Warning, tr("The last workspace could not be read: %1").arg(error));
        return false;
    }
    setWorkspace(w);
    return true;
}

void MainWindow::changed()
{
    if (!loading_ && autosave_)
        saveTimer_.start(1000);
}

void MainWindow::save()
{
    saveTimer_.stop();
    if (!autosave_)
        return;
    QDir().mkpath(AppSettings::dataDirectory());
    QString error;
    if (!workspace().save(lastWorkspace(), error))
        message(tr("The workspace could not be saved: %1").arg(error));
    QSettings state(QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("window.ini")), QSettings::IniFormat);
    if (!isFullScreen()) {
        state.setValue(QStringLiteral("geometry"), saveGeometry());
        state.setValue(QStringLiteral("state"), saveState());
    }
    state.setValue(QStringLiteral("volume"), volume_->value());
}

void MainWindow::saveAs()
{
    QString path = QFileDialog::getSaveFileName(this, tr("Save workspace"), path_.isEmpty() ? QStringLiteral("workspace.json") : path_, tr("Workspaces (*.json)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".json");
    QString error;
    if (!workspace().save(path, error)) {
        QMessageBox::warning(this, tr("Save workspace"), error);
        return;
    }
    path_ = path;
    setWindowTitle(QFileInfo(path).completeBaseName() + QStringLiteral(" - Multi Stream Monitor"));
}

void MainWindow::newWorkspace()
{
    if (!monitor_.streams().empty() &&
        QMessageBox::question(this, tr("New workspace"), tr("Close all streams and start with an empty workspace?")) != QMessageBox::Yes)
        return;
    path_.clear();
    setWindowTitle(QStringLiteral("Multi Stream Monitor"));
    Workspace w;
    w.display = display_;
    w.decoding = decoding_;
    w.rules = monitor_.rules();
    setWorkspace(w);
    changed();
}

void MainWindow::open(const QStringList &addresses, bool allServices)
{
    for (const QString &a : addresses) {
        const QFileInfo info(a);
        const QString type = info.suffix().toLower();
        if (info.isFile() && type == QLatin1String("json")) {
            Workspace w;
            QString error;
            if (!Workspace::load(a, w, error)) {
                QMessageBox::warning(this, tr("Open workspace"), tr("%1\n%2").arg(a, error));
                continue;
            }
            path_ = info.absoluteFilePath();
            setWindowTitle(info.completeBaseName() + QStringLiteral(" - Multi Stream Monitor"));
            setWorkspace(w);
            changed();
        } else if (info.isFile() && (type == QLatin1String("m3u") || type == QLatin1String("m3u8"))) {
            QFile file(a);
            const QString text = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
            if (Workspace::isHls(text)) {
                StreamConfig config;
                config.url = a;
                addStream(config);
                continue;
            }
            const QList<StreamConfig> list = Workspace::parsePlaylist(text, info.absolutePath());
            for (const StreamConfig &config : list)
                addStream(config);
            message(tr("%1 streams added").arg(list.size()));
        } else if (allServices) {
            addServices(a);
        } else {
            StreamConfig config;
            config.url = info.isFile() ? info.absoluteFilePath() : a;
            addStream(config);
        }
    }
}

// ---- Streams ----------------------------------------------------------------------------

void MainWindow::addStream(StreamConfig config, int place)
{
    if (config.id.isEmpty())
        config.id = StreamConfig::newId();
    monitor_.add(config);
    if (place >= 0)
        activeWall_->setPlace(place, config.id);
    else
        activeWall_->add(config.id);
}

void MainWindow::addServices(const QString &address)
{
    auto *finder = new ServiceFinder(address, {}, this);
    connect(finder, &ServiceFinder::finished, this, [this, address](const std::vector<msm::ProgramInfo> &services, const QString &error) {
        if (!error.isEmpty())
            monitor_.note({}, msm::Severity::Warning, QStringLiteral("%1: %2").arg(address, error));
        if (services.empty()) {
            StreamConfig config;
            config.url = address;
            addStream(config);
        }
        for (const msm::ProgramInfo &s : services) {
            StreamConfig config;
            config.url = address;
            config.program = s.id;
            addStream(config);
        }
    });
}

void MainWindow::addStreams()
{
    StreamDialog dialog({}, monitor_.rules(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    // One stream goes to the selected tile when that is free
    const QList<StreamConfig> list = dialog.result();
    const bool here = list.size() == 1 && activeWall_->place(activeWall_->selected()).isEmpty();
    for (const StreamConfig &config : list)
        addStream(config, here ? activeWall_->selected() : -1);
}

void MainWindow::addFiles()
{
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Add files or a playlist"));
    open(paths, false);
}

void MainWindow::editStream()
{
    const Stream *s = monitor_.stream(currentStream());
    if (!s)
        return;
    StreamDialog dialog(s->config, monitor_.rules(), this);
    if (dialog.exec() == QDialog::Accepted)
        monitor_.change(dialog.result().first());
}

void MainWindow::deleteStreams()
{
    QStringList ids{currentStream()};
    if (streamPanel_->isAncestorOf(QApplication::focusWidget()))
        ids = streamPanel_->selected();
    const Stream *first = monitor_.stream(ids.value(0));
    if (!first)
        return;
    const QString question = ids.size() == 1 ? tr("Delete \"%1\" from the workspace?").arg(first->title())
                                             : tr("Delete %1 streams from the workspace?").arg(ids.size());
    if (QMessageBox::question(this, tr("Delete"), question) != QMessageBox::Yes)
        return;
    for (const QString &id : std::as_const(ids)) {
        monitor_.remove(id);
        wall_->removeContent(id);
        for (const WallWindow *w : std::as_const(windows_))
            w->wall()->removeContent(id);
    }
}

QString MainWindow::filePath(const QString &id, const QString &extension) const
{
    const Stream *s = monitor_.stream(id);
    static const QRegularExpression unsafe(QStringLiteral("[^\\w\\-. ]+"), QRegularExpression::UseUnicodePropertiesOption);
    QString name = (s ? s->title() : QStringLiteral("stream")).replace(unsafe, QStringLiteral("_")).left(80).trimmed();
    while (name.startsWith(QLatin1Char('.')))
        name.remove(0, 1);
    QDir().mkpath(settings_.folder);
    const QString stem = QDir(settings_.folder).filePath(QStringLiteral("%1 %2").arg(name.isEmpty() ? QStringLiteral("stream") : name,
                                                                                       QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss"))));
    QString path = stem + QLatin1Char('.') + extension;
    for (int i = 2; QFileInfo::exists(path); ++i)
        path = QStringLiteral("%1 (%2).%3").arg(stem).arg(i).arg(extension);
    return path;
}

void MainWindow::toggleRecording()
{
    const QString id = currentStream();
    const Stream *s = monitor_.stream(id);
    if (!s || !s->channel)
        return updateActions();
    if (s->channel->recordedBytes() >= 0) {
        monitor_.stopRecording(id);
    } else {
        const QString path = filePath(id, s->status.transportStream ? QStringLiteral("ts") : QStringLiteral("mkv"));
        QString error;
        message(monitor_.startRecording(id, path, error) ? tr("Recording to %1").arg(QDir::toNativeSeparators(path)) : tr("Recording failed: %1").arg(error));
    }
    updateActions();
}

void MainWindow::saveSnapshot()
{
    if (const QString id = currentStream(); !id.isEmpty())
        monitor_.saveSnapshot(id, filePath(id, QStringLiteral("png")));
}

void MainWindow::fillTrackMenu()
{
    trackMenu_->clear();
    const Stream *s = monitor_.stream(currentStream());
    for (size_t i = 0; s && i < s->stats.audio.size(); ++i) {
        const auto &a = s->stats.audio[i];
        QAction *entry = trackMenu_->addAction(QStringLiteral("%1  %2 %3 %4").arg(i + 1).arg(QString::fromStdString(a.language), QString::fromStdString(a.codec),
                                                                                              QString::fromStdString(a.layout)).simplified());
        entry->setCheckable(true);
        entry->setChecked(int(i) == s->config.audioTrack);
        connect(entry, &QAction::triggered, this, [this, id = s->config.id, i] {
            monitor_.setAudioTrack(id, int(i));
            changed();
        });
    }
}

// ---- Walls ------------------------------------------------------------------------------

void MainWindow::connectWall(Wall *wall)
{
    connect(wall, &Wall::selectionChanged, this, [this, wall] {
        activeWall_ = wall;
        updateActions();
    });
    connect(wall, &Wall::changed, this, [this] {
        updateActions();
        changed();
    });
    connect(wall, &Wall::menuRequested, this, [this, wall](int index, const QPoint &p) { showTileMenu(wall, index, p); });
    connect(wall, &Wall::filesDropped, this, [this, wall](const QStringList &addresses, int index) {
        activeWall_ = wall;
        for (const QString &a : addresses) {
            const QString type = QFileInfo(a).suffix().toLower();
            if (type == QLatin1String("json") || type.startsWith(QLatin1String("m3u"))) {
                open({a}, false);
            } else {
                StreamConfig config;
                config.url = a;
                addStream(config, index++);
            }
        }
    });
}

WallWindow *MainWindow::addWallWindow(const WallConfig &config, bool visible)
{
    auto *wall = new Wall(&monitor_, &display_);
    wall->setConfig(config);
    auto *window = new WallWindow(wall, this);
    window->setWindowTitle(tr("Wall %1 - Multi Stream Monitor").arg(windows_.size() + 2));
    window->addActions(actions()); // the same keys
    for (QAction *a : wall_->actions())
        wall->addAction(a);
    windows_.append(window);
    connect(window, &WallWindow::activated, this, [this, wall] {
        activeWall_ = wall;
        updateActions();
    });
    connect(window, &WallWindow::closed, this, [this, window] {
        windows_.removeOne(window);
        activeWall_ = wall_;
        window->deleteLater();
        updateActions();
        changed();
    });
    connectWall(wall);
    if (visible) {
        if (config.fullScreen)
            window->showFullScreen();
        else
            window->show();
    }
    return window;
}

void MainWindow::setWallLayout(const Layout &layout)
{
    wall_->setLayout(layout);
}

void MainWindow::editLayout()
{
    LayoutDialog dialog(activeWall_->config().layout, activeWall_->window());
    if (dialog.exec() == QDialog::Accepted)
        activeWall_->setLayout(dialog.result());
}

void MainWindow::fillAssignMenu(QMenu *menu, Wall *wall, int index)
{
    menu->addAction(tr("New stream…"), this, &MainWindow::addStreams);
    menu->addAction(tr("Clock"), this, [wall, index] { wall->setPlace(index, Slot::clock); });
    menu->addAction(tr("Alarm view: the most urgent stream"), this, [wall, index] { wall->setPlace(index, Slot::alarms); });
    menu->addSeparator();
    for (const auto &s : monitor_.streams())
        menu->addAction(s->title(), this, [wall, index, id = s->config.id] { wall->setPlace(index, id); });
}

void MainWindow::showTileMenu(Wall *wall, int index, const QPoint &position)
{
    activeWall_ = wall;
    updateActions();
    if (monitor_.stream(wall->selectedStream())) {
        QMenu menu;
        QMenu *assign = menu.addMenu(tr("Show here"));
        fillAssignMenu(assign, wall, index);
        menu.addSeparator();
        for (QAction *a : tileMenu_->actions())
            menu.addAction(a);
        menu.exec(position);
    } else {
        QMenu menu;
        fillAssignMenu(&menu, wall, index);
        menu.addSeparator();
        menu.addAction(clear_);
        menu.exec(position);
    }
}

void MainWindow::fillScreenMenu(QMenu *menu)
{
    menu->clear();
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        const QRect g = screens[i]->geometry();
        menu->addAction(tr("Screen %1: %2 × %3, %4").arg(i + 1).arg(g.width()).arg(g.height()).arg(screens[i]->name()), this, [this, i] {
            if (activeWall_ == wall_)
                setFullScreen(true, i);
            else
                qobject_cast<WallWindow *>(activeWall_->window())->toggleFullScreen(QGuiApplication::screens().value(i));
        });
    }
}

void MainWindow::toggleFullScreen()
{
    if (activeWall_ == wall_)
        setFullScreen(!isFullScreen());
    else if (auto *window = qobject_cast<WallWindow *>(activeWall_->window()))
        window->toggleFullScreen();
    changed();
}

// Only the wall is left
void MainWindow::setFullScreen(bool on, int screen)
{
    if (on && !isFullScreen()) {
        for (QDockWidget *dock : {streamDock_, detailsDock_, eventDock_}) {
            if (!dock->isHidden()) {
                hiddenDocks_.append(dock);
                dock->hide();
            }
        }
        toolBar_->hide();
        menuBar()->hide();
        statusBar()->hide();
    }
    if (on) {
        if (QScreen *target = QGuiApplication::screens().value(screen); screen >= 0 && target && target != this->screen()) {
            showNormal();
            move(target->geometry().topLeft() + QPoint(40, 40));
        }
        showFullScreen();
    } else if (isFullScreen()) {
        showNormal();
        toolBar_->show();
        menuBar()->show();
        statusBar()->show();
        for (QDockWidget *dock : std::as_const(hiddenDocks_))
            dock->show();
        hiddenDocks_.clear();
    }
}

void MainWindow::startWeb(int port)
{
    webPort_ = std::clamp(port, 1, 65535);
    applySettings();
}

QImage MainWindow::grabWall(int index)
{
    Wall *wall = index == 0 ? wall_ : index > 0 && index <= windows_.size() ? windows_[index - 1]->wall() : nullptr;
    return wall ? wall->grab().toImage() : QImage();
}

// ---- Dialogs and events -----------------------------------------------------------------

void MainWindow::showSettings()
{
    Workspace w = workspace();
    SettingsDialog dialog(w, settings_, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    dialog.apply(w, settings_);
    decoding_ = w.decoding;
    display_ = w.display;
    monitor_.setRules(w.rules);
    applySettings();
    changed();
}

void MainWindow::about()
{
    QMessageBox::about(this, tr("About"),
                       tr("<b>Multi Stream Monitor %1</b><p>Watches many video streams at once.<p>FFmpeg %2, Qt %3")
                           .arg(QStringLiteral(MSM_VERSION), QLatin1String(av_version_info()), QLatin1String(qVersion())));
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    save();
    QMainWindow::closeEvent(event);
    if (event->isAccepted())
        QApplication::quit(); // also with other walls open
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    QStringList addresses;
    for (const QUrl &url : event->mimeData()->urls())
        addresses.append(url.isLocalFile() ? url.toLocalFile() : url.toString());
    open(addresses, false);
}
