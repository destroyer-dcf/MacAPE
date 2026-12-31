#pragma once

#include <QCheckBox>
#include <QPainter>

// A check box drawn as the switch of macOS. In a list it is a whole
// settings row: the name on the left, the switch on the right and a fine
// rule under it, as in System Settings. Inside a grid or a horizontal row
// setRow(false) keeps it compact, switch beside its name. It is still a
// QCheckBox, so every object name, signal and test keeps working.
class MacSwitch : public QCheckBox {
public:
    explicit MacSwitch(const QString& text = QString(), QWidget* parent = nullptr)
        : QCheckBox(text, parent)
    {
        setRow(true);
    }

    void setRow(bool row)
    {
        row_ = row;
        setMinimumHeight(row_ ? 40 : 26);
        setSizePolicy(row_ ? QSizePolicy::Expanding : QSizePolicy::Preferred, QSizePolicy::Fixed);
        updateGeometry();
        update();
    }

    QSize sizeHint() const override
    {
        QFontMetrics metrics(font());
        QString plain = text();
        plain.remove('&');
        const int label = metrics.horizontalAdvance(plain);
        if (row_)
            return QSize(4 + label + 12 + 38 + 4, 40);
        const int textWidth = text().isEmpty() ? 0 : 10 + label;
        return QSize(38 + textWidth + 10, 26);
    }

    QSize minimumSizeHint() const override
    {
        return row_ ? QSize(qMin(sizeHint().width(), 120), 40) : sizeHint();
    }

protected:
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const bool on = isChecked();
        const bool active = isEnabled();
        QRectF track;
        int textLeft = 0;
        int textRight = 0;
        if (row_) {
            track = QRectF(width() - 39, (height() - 22) / 2.0, 37, 22);
            textLeft = 4;
            textRight = static_cast<int>(track.left()) - 8;
        } else {
            track = QRectF(0.5, (height() - 22) / 2.0, 37, 22);
            textLeft = 48;
            textRight = width() - 2;
        }
        painter.setOpacity(active ? 1.0 : 0.45);
        painter.setPen(Qt::NoPen);
        painter.setBrush(on ? QColor(dark ? 0x0A : 0x00, dark ? 0x84 : 0x7A, 0xFF)
                            : (dark ? QColor(0x48, 0x48, 0x4A) : QColor(0xD1, 0xD1, 0xD6)));
        painter.drawRoundedRect(track, 11, 11);
        const QRectF knob(track.left() + (on ? track.width() - 20 : 2), track.top() + 2, 18, 18);
        painter.setBrush(QColor(0, 0, 0, 48));
        painter.drawEllipse(knob.translated(0, 1));
        painter.setBrush(Qt::white);
        painter.drawEllipse(knob);
        if (hasFocus()) {
            painter.setOpacity(1.0);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
            painter.drawRoundedRect(track.adjusted(-3, -3, 3, 3), 14, 14);
        }
        if (!text().isEmpty()) {
            painter.setOpacity(1.0);
            painter.setPen(palette().color(active ? QPalette::Active : QPalette::Disabled, QPalette::WindowText));
            QString plain = text();
            plain.remove('&');
            const QRect textRect(textLeft, 0, qMax(0, textRight - textLeft), height());
            const QString shown = fontMetrics().elidedText(plain, Qt::ElideRight, textRect.width());
            painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, shown);
        }
        if (row_ && hasSwitchBelow()) {
            painter.setOpacity(1.0);
            painter.setPen(QPen(dark ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 22), 1));
            painter.drawLine(QPointF(4, height() - 0.5), QPointF(width() - 4, height() - 0.5));
        }
    }

private:
    bool hasSwitchBelow() const
    {
        const QWidget* parent = parentWidget();
        if (!parent)
            return false;
        for (QObject* object : parent->children()) {
            auto* widget = qobject_cast<QWidget*>(object);
            if (widget && widget != this && widget->inherits("QCheckBox") && widget->isVisible()
                && widget->y() > y())
                return true;
        }
        return false;
    }

    bool row_ = true;
};
