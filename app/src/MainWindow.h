#pragma once

#include "AppSettings.h"
#include "EventLog.h"
#include "Monitor.h"
#include "Notifier.h"
#include "Wall.h"
#include "WebServer.h"

#include <QMainWindow>
#include <QTimer>

class DetailsPanel;
class QDockWidget;
class QLabel;
class QMenu;
class QSlider;
class QTableView;
class StreamPanel;

// An additional wall, usually on another screen
class WallWindow : public QWidget {
    Q_OBJECT

public:
    WallWindow(Wall *wall, QWidget *mainWindow);
    Wall *wall() const { return wall_; }
    void toggleFullScreen(QScreen *screen = nullptr);
    void store(); // position and size into the wall's configuration

signals:
    void closed();
    void activated();

protected:
    void closeEvent(QCloseEvent *event) override;
    bool event(QEvent *event) override;

private:
    Wall *wall_;
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(const AppSettings &settings);
    ~MainWindow() override;

    // The workspace that was open last. False: there is none
    bool restore();
    void open(const QStringList &addresses, bool allServices); // workspaces, playlists, streams
    void setWallLayout(const Layout &layout);
    void setFullScreen(bool on, int screen = -1);
    QImage grabWall(int index = 0);

    Monitor *monitor() { return &monitor_; }
    Wall *wall() { return wall_; }
    EventLog *events() { return &log_; }
    const QList<WallWindow *> &wallWindows() const { return windows_; }
    Workspace workspace() const; // as it is now
    void setWorkspace(const Workspace &workspace);
    void setAutosave(bool on) { autosave_ = on; }
    void startWeb(int port); // for this run, whatever the settings say
    WallWindow *addWallWindow(const WallConfig &config, bool visible = true);

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void createActions();
    void createDocks();
    void connectWall(Wall *wall);
    QAction *action(const QString &text, const QKeySequence &key, std::function<void()> run, int glyph = -1);
    QAction *overlayAction(const QString &text, bool DisplaySettings::*member, const QKeySequence &key = {});
    void updateActions();
    void updateStatus();
    void applySettings();
    void changed(); // saves soon
    void save();

    void addStreams();
    void addFiles();
    void editStream();
    void deleteStreams();
    void addStream(StreamConfig config, int place = -1);
    void addServices(const QString &address);
    void showSettings();
    void editLayout();
    void toggleRecording();
    void saveSnapshot();
    void showTileMenu(Wall *wall, int index, const QPoint &position);
    void fillTrackMenu();
    void fillAssignMenu(QMenu *menu, Wall *wall, int index);
    void fillScreenMenu(QMenu *menu);
    void toggleFullScreen();
    void saveAs();
    void newWorkspace();
    void about();
    void logged(const LogEvent &event);
    QString currentStream() const; // where commands go to
    QString filePath(const QString &id, const QString &extension) const;
    void message(const QString &text);

    AppSettings settings_;
    int webPort_ = 0; // from the command line
    DisplaySettings display_;
    DecodingSettings decoding_;
    Monitor monitor_;
    Notifier notifier_;
    EventLog log_;
    WebServer web_;
    Wall *wall_;
    Wall *activeWall_;
    QList<WallWindow *> windows_;
    QString path_; // of the workspace, empty: only saved automatically
    bool autosave_ = true;
    bool loading_ = false;
    QTimer saveTimer_;

    QDockWidget *streamDock_, *detailsDock_, *eventDock_;
    StreamPanel *streamPanel_;
    DetailsPanel *detailsPanel_;
    QTableView *eventView_;
    QToolBar *toolBar_;
    QList<QDockWidget *> hiddenDocks_; // while the wall fills the screen
    QMenu *layoutMenu_, *trackMenu_, *tileMenu_;
    QLabel *statusLabel_, *alarmLabel_, *pageLabel_;
    QSlider *volume_;
    QAction *listen_, *zoom_, *startStop_, *record_, *snapshot_, *acknowledge_, *reset_, *edit_, *clear_, *delete_, *fullScreen_, *silence_,
        *previousPage_, *nextPage_, *acknowledgeAll_;
    QList<QAction *> cycleActions_;
    std::vector<std::pair<QAction *, bool DisplaySettings::*>> overlayActions_;
};
