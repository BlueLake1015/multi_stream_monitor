#pragma once

#include "Layout.h"

#include <QDialog>
#include <QWidget>

class QSpinBox;

// The grid of a layout: dragging over cells joins them, clicking a joined one divides it
class LayoutEditor : public QWidget {
    Q_OBJECT

public:
    explicit LayoutEditor(const Layout &layout, QWidget *parent = nullptr);
    const Layout &layoutData() const { return layout_; }
    void setGrid(int columns, int rows);
    QSize sizeHint() const override { return {480, 270}; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    QPoint gridAt(const QPoint &position) const;

    Layout layout_;
    QPoint from_, to_;
    bool dragging_ = false;
};

class LayoutDialog : public QDialog {
    Q_OBJECT

public:
    LayoutDialog(const Layout &layout, QWidget *parent);
    const Layout &result() const { return editor_->layoutData(); }

private:
    LayoutEditor *editor_;
    QSpinBox *columns_, *rows_;
};

QIcon layoutIcon(const Layout &layout);
