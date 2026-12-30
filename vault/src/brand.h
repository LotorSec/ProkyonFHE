#pragma once

#include <QPainter>
#include <QPainterPath>
#include <QQuickImageProvider>

// Render the bundled artwork in the current theme. Both the hardware and
// software Qt Quick renderers use the same colors and transparent background.
class Brand final : public QQuickImageProvider {
public:
    Brand() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &requested) override {
        if (id.startsWith("orbit-")) {
            if (size) *size = QSize(576, 576);
            return orbit(id, requested);
        }
        QImage mark(":/prokyon-personal.png");
        if (mark.isNull())
            return {};
        mark = mark.copy(137, 122, 750, 780);
        if (size)
            *size = mark.size();
        if (id == "dark") {
            mark.convertTo(QImage::Format_ARGB32);
            // Lighten navy strokes only. Preserve the gold star and exact alpha.
            for (int y = 0; y < mark.height(); ++y) {
                auto *row = reinterpret_cast<QRgb *>(mark.scanLine(y));
                for (int x = 0; x < mark.width(); ++x) {
                    const QRgb ink = row[x];
                    if (qAlpha(ink) && qRed(ink) <= qBlue(ink) + 40)
                        row[x] = qRgba(242, 242, 242, qAlpha(ink));
                }
            }
        }
        return mark;
    }

private:
    // The original 576-unit dial has many subpixel ticks at UI sizes. Keep
    // the same orbit and star geometry, adjusting detail by *logical* size,
    // independently of the screen's pixel density.
    static QImage orbit(const QString &id, const QSize &requested) {
        const bool badge = id.startsWith("orbit-badge-");
        const bool nav = id.startsWith("orbit-nav-");
        struct Dial {
            qreal rimWidth, arcWidth, starRadius;
            int gapDegrees, ticks;
        };
        const Dial dial = badge ? Dial{34, 25, 88, 29, 0}
                        : nav   ? Dial{23, 17, 66, 20, 12}
                                : Dial{11, 6.5, 42, 10, 72};
        const bool dark = id.endsWith("-dark");
        // Render once per cached texture. QML rotates it around the exact
        // center instead of rasterizing the dial again on every frame.
        const int side = requested.isEmpty() ? 576 : qMin(1024, qMin(requested.width(), requested.height()));
        const int render = side * (side < 256 ? 4 : 2);
        QImage image(render, render, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(render / 2., render / 2.);
        p.scale(render / 576., render / 576.);
        const QColor ink = dark ? QColor("#f2f2f2") : QColor("#102337");
        const QPointF center;
        p.setPen(QPen(ink, dial.rimWidth));
        const qreal rim = badge ? 258 : nav ? 266 : 270;
        p.drawEllipse(center, rim, rim);

        if (!badge) {
            p.setPen(QPen(ink, nav ? 15 : 6));
            p.drawEllipse(center, 216, 216);
            if (!nav) {
                p.setPen(QPen(ink, 5));
                p.drawEllipse(center, 230, 230);
            }
            p.save();
            for (int i = 0; i < dial.ticks; ++i) {
                const bool axis = i % (dial.ticks / 4) == 0;
                if (nav) {
                    p.setPen(QPen(ink, 15, Qt::SolidLine, Qt::FlatCap));
                    p.drawLine(0, -216, 0, axis ? -249 : -237);
                } else {
                    const bool major = i % (dial.ticks / 12) == 0;
                    p.setPen(QPen(ink, major ? 6 : 3.5, Qt::SolidLine, Qt::FlatCap));
                    p.drawLine(0, -230, 0, axis ? -258 : major ? -251 : -242);
                    if (major) p.drawLine(0, -216, 0, axis ? -187 : -199);
                }
                p.rotate(360. / dial.ticks);
            }
            p.restore();
        }
        p.setPen(QPen(ink, dial.arcWidth, Qt::SolidLine, Qt::RoundCap));
        const QRectF tilted = badge ? QRectF(-116, -206, 322, 322) : QRectF(-120, -224, 344, 344);
        p.drawArc(tilted, 108 * 16, 234 * 16);
        const int gap = dial.gapDegrees;
        p.drawArc(QRectF(-146, -146, 292, 292), (45 + gap) * 16, (360 - 2 * gap) * 16);

        p.translate(103, -103);
        p.scale(dial.starRadius, dial.starRadius);
        QPainterPath star;
        star.moveTo(0, -1);
        star.cubicTo(0.16, -0.32, 0.32, -0.16, 1, 0);
        star.cubicTo(0.32, 0.16, 0.16, 0.32, 0, 1);
        star.cubicTo(-0.16, 0.32, -0.32, 0.16, -1, 0);
        star.cubicTo(-0.32, -0.16, -0.16, -0.32, 0, -1);
        p.fillPath(star, dark ? QColor("#f5c350") : QColor("#e4a528"));
        p.end();
        return image.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
};
