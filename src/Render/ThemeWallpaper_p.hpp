#pragma once

#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <cmath>

namespace zml::render {

inline QImage solidWallpaper(QColor color) {
    QImage swatch(1, 1, QImage::Format_RGB32);
    swatch.fill(color);
    return swatch;
}

// Draw once when a theme is applied. All coordinates use a 1600 × 1000 canvas.
inline QImage themeWallpaper(const QString &key) {
    if (!key.startsWith("builtin:zml."))
        return QImage(":/assets/valley.png");
    const auto id = key.sliced(QStringLiteral("builtin:zml.").size());
    if (id == "midnight-oled") return solidWallpaper(Qt::black);
    QImage image(1600, 1000, QImage::Format_RGB32);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QRandomGenerator random(418);
    auto sky = [&](QColor top, QColor horizon) {
        QLinearGradient g(0, 0, 0, 720);
        g.setColorAt(0, top);
        g.setColorAt(1, horizon);
        p.fillRect(image.rect(), g);
    };
    auto disc = [&](int x, int y, int radius, QColor color) {
        p.setBrush(color);
        p.drawEllipse(QPoint(x, y), radius, radius);
    };
    auto stars = [&] {
        for (int i = 0; i < 390; ++i)
            disc(random.bounded(1600), random.bounded(650), i % 16 ? 1 : 2,
                 QColor(213, 242, 255, random.bounded(65, 230)));
    };
    auto waves = [&](int y, int rise, QColor color) {
        QPainterPath band;
        band.moveTo(-1, y);
        band.cubicTo(540, y - rise, 940, y + rise, 1601, y - rise / 2);
        band.lineTo(1601, 1001);
        band.lineTo(-1, 1001);
        p.fillPath(band, color);
    };

    if (id == "arctic-frost") {
        sky("#091637", "#4292ad");
        stars();
        for (int x = 0; x < 1600; ++x) {
            const int y = 360 + 105 * std::sin(x * .005) + 30 * std::cos(x * .011);
            QLinearGradient veil(0, y - 240, 0, y + 45);
            veil.setColorAt(0, Qt::transparent);
            veil.setColorAt(.82, QColor(80, 255, 207, random.bounded(98, 160)));
            veil.setColorAt(1, Qt::transparent);
            p.fillRect(x, y - 240, 1, 285, veil);
        }
        for (int x = -200; x < 1700; x += 190) {
            int y = random.bounded(385, 630);
            p.setBrush(QColor("#b9ecfa"));
            p.drawPolygon(QPolygon{{x - 270, 850}, {x, y}, {x + 280, 850}});
            p.setBrush(QColor("#32608b"));
            p.drawPolygon(QPolygon{{x - 65, 850}, {x, y}, {x + 280, 850}});
        }
        waves(725, 100, "#193858");
    } else if (id == "neon-cyber") {
        sky("#160b38", "#a42d96");
        disc(890, 418, 235, "#ff78b7");
        for (int i = 0; i < 12; ++i)
            p.fillRect(650, 360 + i * 25, 480, 3 + i, QColor("#92207b"));
        for (int x = 0; x < 1600;) {
            int w = random.bounded(42, 105);
            int y = random.bounded(450, 645) - std::abs(x - 850) / 4;
            p.fillRect(x, y, w, 750 - y, QColor("#120e32"));
            QColor neon(x % 2 ? "#54eafa" : "#fa54df");
            p.fillRect(x, y, w, 4, neon);
            for (int j = y + 20; j < 680; j += 14)
                if (random.bounded(4) == 0)
                    p.fillRect(x + 10, j, w / 2, 3, neon);
            x += w;
        }
        waves(697, 0, "#210f4c");
        p.setPen(QPen(QColor("#b340e6"), 2));
        for (int i = -18; i <= 18; ++i)
            p.drawLine(800 + i * 49, 697, 800 + i * 245, 1000);
        for (int i = 0; i < 10; ++i)
            p.drawLine(0, 697 + i * i * 4, 1600, 697 + i * i * 4);
    } else if (id == "amber-terminal") {
        sky("#110f0b", "#482609");
        p.translate(1080, 450);
        p.setPen(QPen(QColor("#a8661c"), 2));
        for (int r = 80; r < 900; r += 80)
            p.drawEllipse(QPoint(), r, r);
        for (int i = 0; i < 120; ++i) {
            p.drawLine(0, 306, 0, i % 5 ? 319 : 336);
            if (i % 10 == 0)
                p.drawLine(0, 0, 0, 850);
            p.rotate(3);
        }
        for (int i = 0; i < 14; ++i) {
            p.setPen(QPen(QColor("#ffba55"), random.bounded(3, 12)));
            int r = random.bounded(90, 580);
            p.drawArc(-r, -r, 2 * r, 2 * r, random.bounded(5760), random.bounded(200, 1600));
        }
    } else if (id == "meadow-blocks") {
        sky("#60bdec", "#fff4bf");
        p.fillRect(1080, 200, 144, 144, QColor("#fffad8"));
        for (int i = 0; i < 20; ++i)
            p.fillRect(random.bounded(50) * 32, random.bounded(3, 14) * 32, random.bounded(2, 9) * 32, 32,
                       QColor(255, 255, 255, 148));
        for (int layer = 0; layer < 3; ++layer)
            for (int x = 0; x < 1600; x += 48) {
                int y = 48 * (11 + layer * 3 + int(3 * std::sin(.006 * x + layer * 2)));
                p.fillRect(x, y, 48, 600,
                           QColor(layer == 0   ? "#68b692"
                                  : layer == 1 ? "#438765"
                                               : "#795235"));
                p.fillRect(x, y, 48, 48, QColor(layer == 0 ? "#b3df86" : layer == 1 ? "#87cf6b" : "#49bc65"));
                p.fillRect(x, y, 48, 9, QColor("#cced86"));
            }
    } else if (id == "sakura-notes") {
        sky("#beaee5", "#ffe3e4");
        disc(1020, 355, 145, "#fff4df");
        waves(590, 380, "#bc90b3");
        waves(690, -310, "#7f628e");
        for (int i = 0; i < 240; ++i) {
            p.save();
            int x = random.bounded(1600);
            p.translate(x, i < 110 ? random.bounded(80, 800) : random.bounded(330) - x / 4);
            p.rotate(random.bounded(360));
            p.setBrush(QColor(i % 2 ? "#fff0f5" : "#fcabc9"));
            for (int j = 0; j < (i < 110 ? 1 : 5); ++j) {
                p.drawEllipse(QRectF(-8, 0, 16, 25));
                p.rotate(72);
            }
            p.restore();
        }
    } else if (id == "apricot-paper") {
        sky("#fff1d8", "#ffc997");
        disc(510, 375, 145, "#e57f4f");
        for (int i = 0; i < 4; ++i) {
            p.setBrush(QColor::fromHsl(25 - i * 3, 147, 194 - i * 27));
            int y = 355 + i * 120;
            p.drawPolygon(QPolygon{
                {0, y}, {520, y + 165}, {1170 - i * 130, y - 70}, {1600, y + 115}, {1600, 1000}, {0, 1000}});
        }
        p.setBrush(QColor(255, 236, 194, 80));
        p.drawPolygon(QPolygon{{1170, 285}, {1600, 470}, {1600, 1000}, {630, 1000}});
    } else if (id == "cloud-white") {
        sky("#8cc4f2", "#ffffff");
        disc(1100, 320, 115, "#fffceb");
        for (int layer = 0; layer < 4; ++layer) {
            QColor cloud = QColor::fromHsl(207, 150, 252 - layer * 9);
            for (int x = -60; x < 1800; x += 110)
                disc(x, 550 + layer * 110 + int(85 * std::sin(.005 * x + layer)), random.bounded(116, 200),
                     cloud);
        }
    } else if (id == "material-mint") {
        sky("#dcffe9", "#83e1c6");
        disc(1250, 260, 360, "#a8f0d0");
        disc(1250, 260, 235, "#dffde3");
        waves(430, 420, "#78d9b5");
        waves(520, -510, "#35b699");
        waves(660, 460, "#108980");
        waves(740, -320, "#115c66");
    } else { // System native
        sky("#96b2c6", "#e1e7ef");
        for (int i = 0; i < 7; ++i) {
            p.setPen(QPen(QColor(255, 255, 255, 95), 2));
            p.setBrush(QColor(35, 66, 97, 68));
            p.drawEllipse(QRectF(-470 + i * 235, 180 + i * 40, 1100, 1100));
        }
    }
    p.end();
    return image;
}
} // namespace zml::render
