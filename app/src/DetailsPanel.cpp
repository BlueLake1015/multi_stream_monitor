#include "DetailsPanel.h"

#include "HistoryPlot.h"
#include "Theme.h"

#include <QHeaderView>
#include <QLabel>
#include <QScrollArea>
#include <QTreeWidget>
#include <QVBoxLayout>

static QTreeWidget *makeTable(const QStringList &headers)
{
    auto *t = new QTreeWidget;
    t->setHeaderLabels(headers);
    t->setRootIsDecorated(false);
    t->setUniformRowHeights(true);
    t->setAlternatingRowColors(true);
    t->setSelectionMode(QAbstractItemView::NoSelection);
    t->setFocusPolicy(Qt::NoFocus);
    t->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    return t;
}

// Fills a table without losing its scroll position. Columns from `numbers` on are aligned to the right.
static void fillTable(QTreeWidget *table, const QList<QStringList> &rows, int numbers)
{
    while (table->topLevelItemCount() > rows.size())
        delete table->takeTopLevelItem(table->topLevelItemCount() - 1);
    for (int r = 0; r < rows.size(); ++r) {
        QTreeWidgetItem *item = table->topLevelItem(r);
        if (!item)
            item = new QTreeWidgetItem(table);
        for (int c = 0; c < rows[r].size(); ++c) {
            item->setText(c, rows[r][c]);
            item->setTextAlignment(c, Qt::AlignVCenter | (c >= numbers ? Qt::AlignRight : Qt::AlignLeft));
        }
    }
}

DetailsPanel::DetailsPanel(Monitor *monitor, QWidget *parent)
    : QWidget(parent), monitor_(monitor), title_(new QLabel), overview_(new QLabel), tabs_(new QTabWidget)
{
    const auto count = [](double v) { return QString::number(qint64(v)); };
    rate_ = new HistoryPlot(tr("Bit rate"), HistoryPlot::Kind::Line, 0, 1000, formatRate);
    loudness_ = new HistoryPlot(tr("Loudness, momentary"), HistoryPlot::Kind::Line, -60, 60,
                                [](double v) { return QStringLiteral("%1 LUFS").arg(v, 0, 'f', std::abs(v - std::round(v)) < 0.05 ? 0 : 1); });
    errors_ = new HistoryPlot(tr("Errors per second"), HistoryPlot::Kind::Bars, 0, 4, count);
    audio_ = makeTable({tr("Track"), tr("Codec"), tr("Layout"), tr("Peak"), tr("M"), tr("S"), tr("I"), tr("Phase")});
    audio_->headerItem()->setToolTip(4, tr("Momentary loudness in LUFS, over 0.4 s"));
    audio_->headerItem()->setToolTip(5, tr("Short-term loudness in LUFS, over 3 s"));
    audio_->headerItem()->setToolTip(6, tr("Integrated loudness in LUFS, since the start or the last reset"));
    audio_->headerItem()->setToolTip(7, tr("Correlation of left and right: 1 is mono, below 0 is out of phase"));
    pids_ = makeTable({tr("PID"), tr("Type"), tr("Language"), tr("Bit rate"), tr("CC errors")});
    checks_ = makeTable({tr("Priority"), tr("Check"), tr("Errors"), tr("Last")});

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    title_->setMargin(8);
    title_->setTextFormat(Qt::PlainText);
    QFont bold = title_->font();
    bold.setBold(true);
    title_->setFont(bold);
    layout->addWidget(title_);
    layout->addWidget(tabs_);

    auto *page = new QWidget;
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(8, 8, 8, 8);
    overview_->setTextFormat(Qt::RichText);
    overview_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    overview_->setWordWrap(true);
    overview_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    pageLayout->addWidget(overview_);
    pageLayout->addWidget(rate_);
    pageLayout->addWidget(loudness_);
    pageLayout->addWidget(errors_);
    pageLayout->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tabs_->setDocumentMode(true);
    tabs_->addTab(scroll, tr("Overview"));
    tabs_->addTab(audio_, tr("Audio"));
    tabs_->addTab(pids_, tr("PIDs"));
    tabs_->addTab(checks_, tr("TR 101 290"));
    connect(tabs_, &QTabWidget::currentChanged, this, &DetailsPanel::update);
    connect(monitor, &Monitor::ticked, this, [this] {
        if (++ticks_ % 5 == 0 && isVisible())
            update();
    });
    show({});
}

void DetailsPanel::show(const QString &id)
{
    id_ = id;
    update();
}

void DetailsPanel::update()
{
    const Stream *s = monitor_->stream(id_);
    title_->setText(s ? s->title() : tr("No stream selected"));
    tabs_->setVisible(s);
    if (!s)
        return;
    switch (tabs_->currentIndex()) {
    case 0: updateOverview(s); break;
    case 1: updateAudio(s); break;
    case 2: updatePids(s); break;
    default: updateChecks(s); break;
    }
}

void DetailsPanel::updateOverview(const Stream *s)
{
    QString rows;
    const auto row = [&](const QString &name, const QString &value) {
        if (!value.isEmpty())
            rows += QStringLiteral("<tr><td style='color:#8d939d; padding-right:12px'>%1</td><td>%2</td></tr>").arg(QString(name).replace(QLatin1Char(' '), QChar::Nbsp), value.toHtmlEscaped());
    };
    const auto &t = s->stats;
    const msm::Micros now = msm::nowUs();
    row(tr("State"), s->healthText());
    row(tr("Input"), QString::fromStdString(s->status.format));
    // One long word would make the whole page wider
    row(tr("Address"), overview_->fontMetrics().elidedText(s->config.url, Qt::ElideMiddle, std::max(60, overview_->width() - 110)));
    overview_->setToolTip(s->config.url.toHtmlEscaped());
    if (!s->status.error.empty())
        row(tr("Last fault"), QString::fromStdString(s->status.error));
    if (t.width) {
        row(tr("Video"), s->formatText() + (t.videoProfile.empty() ? QString() : QStringLiteral(" ") + QString::fromStdString(t.videoProfile)) +
                             (t.aspectHeight ? QStringLiteral(", %1:%2").arg(t.aspectWidth).arg(t.aspectHeight) : QString()) +
                             (t.transfer.empty() ? QString() : QStringLiteral(", HDR ") + QString::fromStdString(t.transfer)) +
                             (t.pixelFormat.empty() ? QString() : QStringLiteral(", ") + QString::fromStdString(t.pixelFormat)));
        row(tr("Video rate"), formatRate(t.videoKbps));
        row(tr("Decoder"), tr("%1, %2 pictures dropped, %3 errors").arg(QString::fromStdString(t.decoder)).arg(t.droppedPictures).arg(t.videoErrors));
        row(tr("Picture"), tr("brightness %1 %, change %2 %").arg(double(t.video.brightness), 0, 'f', 0).arg(double(t.video.motion), 0, 'f', 1));
    }
    if (!t.subtitles.empty() || t.captions) {
        QStringList names;
        for (const std::string &name : t.subtitles)
            names.append(QString::fromStdString(name));
        if (t.captions)
            names.append(tr("closed captions"));
        row(tr("Subtitles"), names.join(QLatin1String(", ")));
    }
    if (s->status.rtpPackets)
        row(tr("RTP"), tr("%1 of %2 packets lost").arg(s->status.rtpLost).arg(s->status.rtpPackets + s->status.rtpLost));
    if (s->status.reconnects)
        row(tr("Reconnects"), QString::number(s->status.reconnects));
    if (s->ts) {
        row(tr("Multiplex"), tr("%1, %2 null packets").arg(formatRate(s->ts->kbps), formatRate(s->ts->nullKbps)));
        row(tr("Network"), QString::fromStdString(s->ts->network));
        if (s->ts->utc)
            row(tr("Stream time"), QDateTime::fromSecsSinceEpoch(s->ts->utc).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        if (const auto *service = s->service()) {
            row(tr("Service"), QStringLiteral("%1 %2 (%3)").arg(service->id).arg(QString::fromStdString(service->name), QString::fromStdString(service->provider)));
            if (s->status.live)
                row(tr("Delay factor"), QStringLiteral("%1 ms").arg(service->delayFactorMs, 0, 'f', 1));
            for (const auto &[label, event] : {std::pair(tr("Now"), &service->now), std::pair(tr("Next"), &service->next)})
                if (!event->name.empty())
                    row(label, QDateTime::fromSecsSinceEpoch(event->start).toString(QStringLiteral("HH:mm ")) + QString::fromStdString(event->name));
        }
    }
    if (s->status.lastData)
        row(tr("Last data"), tr("%1 s ago").arg(double(now - s->status.lastData) / msm::Second, 0, 'f', 1));
    if (s->channel && s->channel->recordedBytes() >= 0)
        row(tr("Recording"), QStringLiteral("%1 MB").arg(double(s->channel->recordedBytes()) / 1e6, 0, 'f', 1));
    overview_->setText(QStringLiteral("<table cellspacing='0' cellpadding='2'>%1</table>").arg(rows));

    std::vector<HistoryPlot::Value> rate, loudness, errors;
    for (const HistoryPoint &p : s->history) {
        rate.push_back({p.time, double(p.kbps)});
        loudness.push_back({p.time, double(p.loudness)});
        errors.push_back({p.time, double(p.errors)});
    }
    rate_->setValues(std::move(rate));
    loudness_->setValues(std::move(loudness));
    errors_->setValues(std::move(errors));
    loudness_->setVisible(s->stats.hasAudio);
}

void DetailsPanel::updateAudio(const Stream *s)
{
    QList<QStringList> rows;
    const auto number = [](float v) { return v <= -100 ? QStringLiteral("–") : QString::number(double(v), 'f', 1); };
    for (size_t i = 0; i < s->stats.audio.size(); ++i) {
        const auto &a = s->stats.audio[i];
        const auto peak = std::max_element(a.levels.hold.begin(), a.levels.hold.begin() + std::clamp(a.levels.channels, 1, msm::kMeterChannels));
        rows.append({QStringLiteral("%1%2%3").arg(int(i) == s->stats.listenTrack ? QStringLiteral("● ") : QString()).arg(i + 1)
                         .arg(a.language.empty() ? QString() : QStringLiteral(" ") + QString::fromStdString(a.language)),
                     QStringLiteral("%1 %2 kbit/s").arg(QString::fromStdString(a.codec)).arg(a.kbps, 0, 'f', 0),
                     QStringLiteral("%1 %2 kHz").arg(QString::fromStdString(a.layout)).arg(a.sampleRate / 1000.0), number(*peak),
                     number(a.levels.momentary), number(a.levels.shortTerm), number(a.levels.integrated),
                     a.levels.channels == 2 ? QString::number(double(a.levels.correlation), 'f', 2) : QString()});
    }
    fillTable(audio_, rows, 3);
}

void DetailsPanel::updatePids(const Stream *s)
{
    QList<QStringList> rows;
    if (s->ts) {
        const auto *service = s->service();
        const auto add = [&](const msm::TsPid &p) {
            QString kind = QString::fromStdString(p.kind);
            if (p.pcr)
                kind += tr(", PCR");
            if (p.scrambled)
                kind += tr(", scrambled");
            if (p.missing)
                kind += tr(", missing");
            rows.append({QStringLiteral("%1 (0x%2)").arg(p.pid).arg(p.pid, 4, 16, QLatin1Char('0')), kind.isEmpty() ? tr("not announced") : kind,
                         QString::fromStdString(p.language), formatRate(p.kbps), QString::number(p.continuityErrors)});
        };
        // The service first, then the rest of the multiplex
        const auto own = [&](const msm::TsPid &p) {
            return service && (p.pid == service->pmtPid || std::find(service->pids.begin(), service->pids.end(), p.pid) != service->pids.end());
        };
        for (const auto &p : s->ts->pids)
            if (own(p))
                add(p);
        for (const auto &p : s->ts->pids)
            if (!own(p))
                add(p);
    }
    fillTable(pids_, rows, 3);
}

void DetailsPanel::updateChecks(const Stream *s)
{
    QList<QStringList> rows;
    const msm::Micros now = msm::nowUs();
    for (int i = 0; s->ts && i < msm::kTsChecks; ++i) {
        const auto &c = s->ts->checks[size_t(i)];
        rows.append({QString::number(msm::tsCheckPriority(msm::TsCheck(i))), QLatin1String(msm::tsCheckName(msm::TsCheck(i))), QString::number(c.count),
                     c.last ? tr("%1 ago").arg(formatSeconds(double(now - c.last) / msm::Second)) : QString()});
    }
    fillTable(checks_, rows, 2);
}
