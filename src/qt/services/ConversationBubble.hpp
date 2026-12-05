// SPDX-License-Identifier: MIT
#pragma once
#include <QDialog>
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <cmath>
namespace mmp::qtapp
{
class TalkInput final : public QDialog
{
  public:
    explicit TalkInput(QWidget *pet)
        : QDialog(pet, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
    {
    }

  protected:
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::WindowDeactivate && isVisible())
            hide();
        return QDialog::event(e);
    }
    void keyPressEvent(QKeyEvent *e) override
    {
        if (e->key() == Qt::Key_Escape)
        {
            hide();
            return;
        }
        QDialog::keyPressEvent(e);
    }
};
class ConversationBubble final : public QLabel
{
  public:
    explicit ConversationBubble(QWidget *owner)
        : QLabel(owner, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setTextFormat(Qt::PlainText);
        setObjectName("petSpeechBubble");
        QFont body = font();
        body.setPixelSize(15);
        setFont(body);
    }
    void place(QPoint head, const QRect &area, int headHalf, const QList<QRect> &avoid,
               double clock)
    {
        age = clock;
        const int maxWidth = std::clamp(area.width() - 54, 40, 300);
        const int flags =
            Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap | Qt::TextWrapAnywhere;
        QFontMetrics fm(font());
        QString shown = property("speechText").toString();
        dots = shown.isEmpty();
        auto measure = [&](const QString &v) {
            return fm.boundingRect(QRect(0, 0, maxWidth, 10000), flags, v);
        };
        auto measured = measure(dots ? "..." : shown);
        if (measured.height() > fm.lineSpacing() * 8)
        {
            int low = 0, high = shown.size();
            while (low < high)
            {
                const auto mid = (low + high) / 2;
                if (measure(QStringLiteral("…") + shown.mid(mid)).height() > fm.lineSpacing() * 8)
                    low = mid + 1;
                else
                    high = mid;
            }
            shown = QStringLiteral("…") + shown.mid(low);
            measured = measure(shown);
        }
        visibleText = shown;
        auto speaker = property("speaker").toString();
        QFont label = font();
        label.setBold(true);
        label.setPixelSize(12);
        const int tag = std::min(maxWidth, QFontMetrics(label).horizontalAdvance(speaker) + 20);
        int w = std::min(area.width(), std::max({72, measured.width() + 30, tag + 28})),
            h = std::min(area.height(), std::max(fm.lineSpacing(), measured.height()) + 34);
        int x = head.x() - w / 2, y = head.y() - h - 19;
        bool above = y - 12 >= area.top() + 8;
        bool rightSide = true;
        if (above)
        {
            const int lo = head.x() - w + 26, hi = head.x() - 26;
            auto score = [&](int xx) {
                long cost = 0;
                for (const auto &r : avoid)
                {
                    auto i = r.intersected(QRect(xx, y - 11, w, h + 11));
                    cost += i.width() * i.height();
                }
                return cost;
            };
            QList<int> options{x, lo, hi};
            for (const auto &r : avoid)
            {
                options << r.left() - w - 10 << r.right() + 10;
            }
            int best = x;
            long cost = score(best);
            for (int c : options)
            {
                c = std::clamp(c, std::min(lo, hi), std::max(lo, hi));
                auto cover = score(c);
                if (cover < cost || (cover == cost && std::abs(c - x) < std::abs(best - x)))
                {
                    best = c;
                    cost = cover;
                }
            }
            x = best;
        }
        else
        {
            x = head.x() + headHalf + 18;
            y = head.y();
            if (x + w > area.right() - 8)
            {
                rightSide = false;
                x = head.x() - headHalf - 18 - w;
            }
        }
        x = std::clamp(x, area.left() + 2, std::max(area.left() + 2, area.right() - w - 1));
        y = std::clamp(y, area.top() + 12, std::max(area.top() + 12, area.bottom() - h - 2));
        QRect box(x, y, w, h);
        QPoint tip;
        if (above)
            tip = {std::clamp(head.x(), x + 10, x + w - 10), std::min(y + h + 18, area.bottom())};
        else
            tip = {std::clamp(rightSide ? x - 17 : x + w + 17, area.left(), area.right()),
                   std::clamp(head.y() + 8, y + 10, y + h - 10)};
        auto bounds = box.adjusted(-2, -12, 2, 2).united(QRect(tip, QSize(1, 1))).intersected(area);
        setGeometry(bounds);
        body = QRectF(box.translated(-bounds.topLeft()));
        point = tip - bounds.topLeft();
        up = above;
        right = rightSide;
        tagWidth = tag;
        update();
    }
    void fade(float progress)
    {
        opacity = 1 - std::clamp(progress, 0.f, 1.f);
        update();
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setOpacity(opacity);
        QPainterPath shape;
        shape.addRoundedRect(body, 18, 18);
        QPainterPath tail;
        if (up)
        {
            double x = std::clamp(point.x(), int(body.left() + 19),
                                  std::max(int(body.left() + 19), int(body.right() - 19)));
            tail.moveTo(x - 9, body.bottom() - 4);
            tail.quadTo(x - 3, body.bottom() + 8, point.x(), point.y());
            tail.quadTo(x + 4, body.bottom() + 6, x + 10, body.bottom() - 4);
        }
        else
        {
            double x = right ? body.left() + 4 : body.right() - 4,
                   y = std::clamp(double(point.y()), body.top() + 16, body.bottom() - 16);
            tail.moveTo(x, y - 8);
            tail.quadTo(point.x() + 2, y, point.x(), point.y());
            tail.quadTo(x + (right ? -5 : 5), y + 4, x, y + 9);
        }
        tail.closeSubpath();
        shape = shape.united(tail);
        QLinearGradient gradient(body.topLeft(), body.bottomRight());
        gradient.setColorAt(0, QColor("#ffffff"));
        gradient.setColorAt(1, QColor("#f1fcff"));
        p.setBrush(gradient);
        p.setPen(QPen(QColor("#31495c"), 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(shape);
        QRectF tag(body.left() + 14, body.top() - 10, tagWidth, 21);
        QLinearGradient tint(tag.topLeft(), tag.topRight());
        tint.setColorAt(0, QColor("#39c9bb"));
        tint.setColorAt(1, QColor("#549bd1"));
        p.setPen(Qt::NoPen);
        p.setBrush(tint);
        p.drawRoundedRect(tag, 10, 10);
        auto f = font();
        f.setBold(true);
        f.setPixelSize(12);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(tag, Qt::AlignCenter,
                   QFontMetrics(f).elidedText(property("speaker").toString(), Qt::ElideRight,
                                              int(tag.width() - 12)));
        const auto words = body.adjusted(14, 16, -14, -8);
        if (dots)
        {
            p.setPen(Qt::NoPen);
            for (int i = 0; i < 3; ++i)
            {
                p.setBrush(QColor(i == 1 ? "#ff6f98" : "#39c9bb"));
                p.drawEllipse(
                    QPointF(words.left() + 8 + 12 * i,
                            words.center().y() - std::max(0., std::sin(age * 6 - i * .9)) * 5),
                    3.5, 3.5);
            }
        }
        else
        {
            p.setPen(QColor("#263d50"));
            p.setFont(font());
            p.drawText(words,
                       Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap | Qt::TextWrapAnywhere,
                       visibleText);
        }
    }

  private:
    QString visibleText;
    QRectF body;
    QPoint point;
    double age = 0;
    int tagWidth = 0;
    float opacity = 1;
    bool up = true, right = false, dots = false;
};
} // namespace mmp::qtapp
