#pragma once

#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

// One measurement over the last five minutes, one value per second
class HistoryPlot : public QWidget {
    Q_OBJECT

public:
    enum class Kind { Line, Bars };
    struct Value {
        qint64 time; // seconds since 1970
        double value;
    };
    using Format = std::function<QString(double)>;

    // Values below floor count as "nothing"; at least least is shown on the axis
    HistoryPlot(const QString &title, Kind kind, double floor, double least, Format format, QWidget *parent = nullptr);
    void setValues(std::vector<Value> values);
    QSize sizeHint() const override { return {280, 104}; }
    QSize minimumSizeHint() const override { return {180, 90}; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    const QString title_;
    const Kind kind_;
    const double floor_, least_;
    const Format format_;
    std::vector<Value> values_;
    int hover_ = -1; // x of the mouse
};
