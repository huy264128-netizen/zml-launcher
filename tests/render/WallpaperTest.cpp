#include "../../src/Render/Wallpaper_p.hpp"
#include "../../src/Render/ThemeWallpaper_p.hpp"
#include "../../src/Gui/CardGlass_p.hpp"
#include <QFrame>
#include <QRhiWidget>
#include <QtTest>

class WallpaperTest final : public QObject {
    Q_OBJECT
    static double variation(const QImage &image, const QRect &area) {
        double total = 0;
        for (int y = area.top(); y <= area.bottom(); ++y)
            for (int x = area.left(); x <= area.right(); ++x)
                total += qAbs(qGray(image.pixel(x, y)) - qGray(image.pixel(x + 1, y)));
        return total;
    }

private slots:
    void cardTintAndBlur() {
        QWidget window;
        window.resize(800, 500);
        QWidget bar(&window);
        bar.setFixedHeight(40);
        zml::render::Wallpaper wallpaper(&window, &bar, nullptr, nullptr, nullptr);
        QFrame card(&window);
        card.setGeometry(110, 120, 390, 180);
        card.setStyleSheet("background:transparent; border:1px solid white; border-radius:12px;");
        new zml::render::CardGlass(&card);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto snapshot = [&] {
            return window.grab().toImage().scaled(window.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        };
        const QRect detail(130, 140, 340, 125);
        const auto glass = snapshot();
        wallpaper.setVisualEffect(VisualEffect::Liquid);
        const auto liquid = snapshot();
        wallpaper.setVisualEffect(VisualEffect::Off);
        const auto tint = snapshot();
        QVERIFY(liquid.copy(110, 135, 8, 135) != tint.copy(110, 135, 8, 135));
        QCOMPARE(liquid.copy(525, 120, 180, 150), tint.copy(525, 120, 180, 150));
        QVERIFY(variation(liquid, detail) > variation(glass, detail));
        card.hide();
        const auto clear = snapshot();
        QVERIFY(variation(glass, detail) < variation(tint, detail) * 0.45);
        QVERIFY(variation(tint, detail) > variation(clear, detail) * 0.15);
        QVERIFY(variation(tint, detail) < variation(clear, detail) * 0.5);
        QCOMPARE(glass.copy(525, 120, 180, 150), clear.copy(525, 120, 180, 150));
        wallpaper.setVisualEffect(VisualEffect::Frosted);
        card.move(90, 110);
        card.show();
        const auto moved = snapshot();
        // Fractional device scaling can round the interpolated color by one level.
        for (int y = detail.top(); y <= detail.bottom(); ++y)
            for (int x = detail.left(); x <= detail.right(); ++x)
                QVERIFY(qAbs(qGray(moved.pixel(x, y)) - qGray(glass.pixel(x, y))) <= 1);
    }

    void glassAndFallback() {
        QWidget window;
        window.resize(800, 500);
        window.setAttribute(Qt::WA_TranslucentBackground);
        QWidget bar(&window), dock(&window), sidebar(&window), page(&window);
        bar.setGeometry(0, 0, 800, 48);
        dock.setGeometry(10, 120, 50, 230);
        sidebar.setGeometry(440, 70, 340, 400);
        page.setGeometry(80, 70, 330, 400);
        QWidget guide(&window), toggle(&window), footer(&window), content(&page), controls(&content);
        for (auto *extra : {&guide, &toggle, &footer}) {
            extra->setGeometry(440, 90, 330, 300);
            extra->hide();
        }
        content.setGeometry(0, 0, 600, 400);
        controls.setGeometry(30, 40, 290, 240);
        controls.hide();
        zml::render::Wallpaper backdrop(&window, &bar, &dock, &sidebar, &page,
                                        &guide, &toggle, &footer, &controls);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QPointer<QRhiWidget> gpu = backdrop.findChild<QRhiWidget *>();
        QCOMPARE(bool(gpu), qgetenv("ZML_RENDERER") == "rhi");
        const auto snapshot = [&] {
            QCoreApplication::processEvents();
            auto pixels = gpu ? gpu->grabFramebuffer() : backdrop.grab().toImage();
            return pixels.scaled(window.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        };
        const auto frosted = snapshot();
        QVERIFY(!frosted.isNull());
        backdrop.setVisualEffect(VisualEffect::Liquid);
        const auto liquid = snapshot();
        backdrop.setVisualEffect(VisualEffect::Off);
        const auto unblurred = snapshot();
        QVERIFY(liquid.copy(440, 90, 8, 180) != unblurred.copy(440, 90, 8, 180));
        QCOMPARE(liquid.copy(110, 110, 200, 200), unblurred.copy(110, 110, 200, 200));
        QVERIFY(variation(liquid, QRect(480, 135, 240, 180)) > variation(frosted, QRect(480, 135, 240, 180)));
        backdrop.setVisualEffect(VisualEffect::Frosted);
        QCOMPARE(snapshot(), frosted);
        sidebar.hide();
        const auto clear = snapshot();
        const QRect detail(480, 135, 240, 180);
        QVERIFY(variation(clear, detail) > 10000);
        QCOMPARE(variation(unblurred, detail), variation(clear, detail));
        const QRect title(80, 2, 630, 25);
        QVERIFY(variation(unblurred, title) > variation(frosted, title));
        QVERIFY(variation(frosted, detail) < 0.35 * variation(clear, detail));
        QCOMPARE(clear.pixelColor(300, 200), frosted.pixelColor(300, 200));
        for (auto *extra : {&guide, &toggle, &footer}) {
            extra->show();
            QVERIFY(variation(snapshot(), detail) < 0.35 * variation(clear, detail));
            extra->hide();
            QCOMPARE(variation(snapshot(), detail), variation(clear, detail));
        }
        const QRect launch(140, 145, 220, 160);
        controls.show();
        QVERIFY(variation(snapshot(), launch) < 0.35 * variation(clear, launch));
        content.move(230, 0);
        const auto scrolled = snapshot();
        QCOMPARE(variation(scrolled, detail), variation(clear, detail));
        QCOMPARE(scrolled.pixelColor(200, 200), clear.pixelColor(200, 200));
        content.move(0, 0);
        page.hide();
        QCOMPARE(variation(snapshot(), launch), variation(clear, launch));
        page.setProperty("glass", true);
        page.show();
        controls.hide();
        QVERIFY(variation(snapshot(), launch) < 0.35 * variation(clear, launch));
        sidebar.show();
        sidebar.move(90, 75);
        const auto moved = snapshot();
        QCOMPARE(clear.pixelColor(560, 200), moved.pixelColor(560, 200));
        window.resize(1024, 640);
        QTRY_COMPARE(backdrop.size(), window.size());
        const auto previous = snapshot();
        QImage replacement(600, 600, QImage::Format_RGB32);
        replacement.fill(Qt::red);
        backdrop.setImage(replacement);
        QVERIFY(snapshot() != previous);
        QVERIFY(snapshot().pixelColor(500, 220).red() > 245);
        replacement.fill(Qt::green);
        backdrop.setImage(replacement);
        QVERIFY(snapshot().pixelColor(500, 220).green() > 245);
        backdrop.setImage(zml::render::themeWallpaper("builtin:zml.midnight-oled"));
        const auto black = snapshot();
        for (auto y : {0, 210, 639})
            QCOMPARE(black.pixelColor(320, y), QColor(Qt::black));
        backdrop.setTransparency(60);
        QVERIFY(qAbs(snapshot().pixelColor(320, 210).alpha() - 102) <= 1);
        backdrop.setTransparency(100);
        QCOMPARE(snapshot().pixelColor(320, 210).alpha(), 0);
        backdrop.setTransparency(0);
        backdrop.setImage(QImage(":/assets/valley.png"));
        QCOMPARE(snapshot(), previous);
        if (gpu) {
            QVERIFY(QMetaObject::invokeMethod(gpu, "renderFailed"));
            QTRY_VERIFY(!gpu);
            QVERIFY(variation(snapshot(), detail) > 10000);
        }
    }
};
QTEST_MAIN(WallpaperTest)
#include "WallpaperTest.moc"
