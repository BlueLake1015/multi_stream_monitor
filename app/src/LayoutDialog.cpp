#include "LayoutDialog.h"

#include "Theme.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

LayoutEditor::LayoutEditor(const Layout &layout, QWidget *parent) : QWidget(parent), layout_(layout)
{
    setMinimumSize(320, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void LayoutEditor::setGrid(int columns, int rows)
{
    const Layout old = layout_;
    layout_ = Layout::grid(columns, rows);
    for (const QRect &c : old.cells) // joined cells stay when they still fit
        if (c.size() != QSize(1, 1) && c.right() < columns && c.bottom() < rows)
            layout_.merge(c);
    update();
}

QPoint LayoutEditor::gridAt(const QPoint &position) const
{
    return {std::clamp(position.x() * layout_.columns / std::max(width(), 1), 0, layout_.columns - 1),
            std::clamp(position.y() * layout_.rows / std::max(height(), 1), 0, layout_.rows - 1)};
}

void LayoutEditor::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Theme::base);
    const QRect selection = QRect(from_, QSize(1, 1)) | QRect(to_, QSize(1, 1));
    for (int i = 0; i < layout_.cells.size(); ++i) {
        const QRect r = layout_.place(i, rect(), 3);
        const bool chosen = dragging_ && layout_.cells[i].intersects(selection);
        p.fillRect(r, chosen ? QColor(0x27, 0x4d, 0x7e) : Theme::raised);
        p.setPen(chosen ? Qt::white : Theme::dim);
        p.drawText(r, Qt::AlignCenter, QString::number(i + 1));
    }
}

void LayoutEditor::mousePressEvent(QMouseEvent *event)
{
    from_ = to_ = gridAt(event->pos());
    dragging_ = true;
    update();
}

void LayoutEditor::mouseMoveEvent(QMouseEvent *event)
{
    if (dragging_) {
        to_ = gridAt(event->pos());
        update();
    }
}

void LayoutEditor::mouseReleaseEvent(QMouseEvent *event)
{
    if (!dragging_)
        return;
    dragging_ = false;
    to_ = gridAt(event->pos());
    if (from_ == to_)
        layout_.split(layout_.cellAt(from_));
    else
        layout_.merge(QRect(from_, QSize(1, 1)) | QRect(to_, QSize(1, 1)));
    update();
}

LayoutDialog::LayoutDialog(const Layout &layout, QWidget *parent)
    : QDialog(parent), editor_(new LayoutEditor(layout)), columns_(new QSpinBox), rows_(new QSpinBox)
{
    setWindowTitle(tr("Edit layout"));
    for (QSpinBox *box : {columns_, rows_})
        box->setRange(1, 12);
    columns_->setValue(layout.columns);
    rows_->setValue(layout.rows);
    const auto resizeGrid = [this] { editor_->setGrid(columns_->value(), rows_->value()); };
    connect(columns_, &QSpinBox::valueChanged, this, resizeGrid);
    connect(rows_, &QSpinBox::valueChanged, this, resizeGrid);

    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Columns")));
    top->addWidget(columns_);
    top->addSpacing(12);
    top->addWidget(new QLabel(tr("Rows")));
    top->addWidget(rows_);
    top->addStretch();
    auto *hint = new QLabel(tr("Drag across tiles to join them. Click a joined tile to divide it."));
    hint->setEnabled(false);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *box = new QVBoxLayout(this);
    box->addLayout(top);
    box->addWidget(editor_, 1);
    box->addWidget(hint);
    box->addWidget(buttons);
}

QIcon layoutIcon(const Layout &layout)
{
    QPixmap pixmap(48, 32);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    for (int i = 0; i < layout.cells.size(); ++i)
        p.fillRect(layout.place(i, QRect(1, 1, 46, 30), layout.columns > 6 ? 1 : 2), layout.cells[i].width() > 1 ? Theme::accent : QColor(0x8d, 0x93, 0x9d));
    p.end();
    return QIcon(pixmap);
}
