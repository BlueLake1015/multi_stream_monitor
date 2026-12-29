#include "StreamPanel.h"

#include "Theme.h"
#include "Wall.h"

#include <QHeaderView>
#include <QMimeData>
#include <QPainter>
#include <QVBoxLayout>

class StreamPanel::List : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

protected:
    QStringList mimeTypes() const override { return {QLatin1String(kStreamMime)}; }
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override
    {
        QStringList ids;
        for (const QTreeWidgetItem *item : items)
            ids.append(item->data(0, Qt::UserRole).toString());
        auto *mime = new QMimeData;
        mime->setData(QLatin1String(kStreamMime), ids.join(QLatin1Char('\n')).toUtf8());
        return mime;
    }
};

static QIcon dot(const QColor &color)
{
    static QHash<QRgb, QIcon> icons;
    QIcon &icon = icons[color.rgb()];
    if (icon.isNull()) {
        QPixmap pixmap(32, 32);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QRectF(6, 6, 20, 20));
        p.end();
        icon = QIcon(pixmap);
    }
    return icon;
}

StreamPanel::StreamPanel(Monitor *monitor, QWidget *parent)
    : QWidget(parent), monitor_(monitor), filter_(new QLineEdit), list_(new List)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(4);
    auto *top = new QVBoxLayout;
    top->setContentsMargins(6, 0, 6, 0);
    top->addWidget(filter_);
    layout->addLayout(top);
    layout->addWidget(list_);
    filter_->setPlaceholderText(tr("Search"));
    filter_->setClearButtonEnabled(true);

    list_->setColumnCount(3);
    list_->setHeaderLabels({tr("Stream"), tr("State"), tr("Bit rate")});
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setDragDropMode(QAbstractItemView::DragOnly);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    list_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    list_->setColumnWidth(1, 96);

    connect(filter_, &QLineEdit::textChanged, this, &StreamPanel::applyFilter);
    connect(monitor, &Monitor::streamsChanged, this, &StreamPanel::rebuild);
    connect(monitor, &Monitor::ticked, this, [this] {
        if (++ticks_ % 5 == 0 && isVisible())
            update();
    });
    connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] {
        const QStringList ids = selected();
        if (!quiet_ && ids.size() == 1)
            emit selectionChanged(ids.first());
    });
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) { emit activated(item->data(0, Qt::UserRole).toString()); });
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint &p) { emit menuRequested(list_->viewport()->mapToGlobal(p)); });
    rebuild();
}

QStringList StreamPanel::selected() const
{
    QStringList ids;
    for (int i = 0; i < list_->topLevelItemCount(); ++i)
        if (const auto *item = list_->topLevelItem(i); item->isSelected())
            ids.append(item->data(0, Qt::UserRole).toString());
    return ids;
}

void StreamPanel::select(const QString &id)
{
    if (selected() == QStringList(id))
        return;
    quiet_ = true;
    list_->clearSelection();
    for (int i = 0; i < list_->topLevelItemCount(); ++i)
        if (auto *item = list_->topLevelItem(i); item->data(0, Qt::UserRole).toString() == id)
            list_->setCurrentItem(item);
    quiet_ = false;
}

void StreamPanel::rebuild()
{
    const QStringList before = selected();
    quiet_ = true;
    list_->clear();
    for (const auto &s : monitor_->streams()) {
        auto *item = new QTreeWidgetItem(list_);
        item->setData(0, Qt::UserRole, s->config.id);
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        item->setSelected(before.contains(s->config.id));
    }
    quiet_ = false;
    update();
    applyFilter();
}

void StreamPanel::update()
{
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = list_->topLevelItem(i);
        const Stream *s = monitor_->stream(item->data(0, Qt::UserRole).toString());
        if (!s)
            continue;
        QColor color = Theme::dim;
        switch (s->health()) {
        case Stream::Health::Good: color = Theme::good; break;
        case Stream::Health::Warning: color = Theme::warning; break;
        case Stream::Health::Error: color = Theme::serious; break;
        case Stream::Health::Critical: color = Theme::critical; break;
        default: break;
        }
        item->setIcon(0, dot(color));
        item->setText(0, s->title());
        item->setToolTip(0, s->config.url + (s->config.program ? tr("\nService %1").arg(s->config.program) : QString()));
        item->setText(1, s->healthText());
        item->setToolTip(1, s->healthText());
        item->setText(2, s->stats.totalKbps > 0 ? formatRate(s->stats.totalKbps) : QString());
    }
}

void StreamPanel::applyFilter()
{
    const QString text = filter_->text();
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = list_->topLevelItem(i);
        item->setHidden(!item->text(0).contains(text, Qt::CaseInsensitive) && !item->toolTip(0).contains(text, Qt::CaseInsensitive));
    }
}
