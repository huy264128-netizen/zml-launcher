#pragma once

#include "CardBackdrop_p.hpp"
#include "../../include/AppContext/VisualEffect.hpp"
#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>
#include <QPointer>
#include <array>

namespace zml::render {

struct Scene {
    QImage image{":/assets/valley.png"};
    // Dock, sidebar, workspace, guide, sidebar toggle, footer, launch controls.
    static constexpr std::array radii{20, 17, 16, 10, 12, 8, 18};
    std::array<QRect, radii.size()> panels{};
    QColor sky;
    VisualEffect effect = VisualEffect::Frosted;
    int barHeight = 0;
    float opacity = 1.f;
    // A single pixel represents a flat fill without shading or refraction.
    bool solid() const { return image.size() == QSize(1, 1); }

    QRectF cover(const QSize &viewport) const {
        const auto extent = image.size().scaled(viewport, Qt::KeepAspectRatioByExpanding);
        return {(viewport.width() - extent.width()) * 0.5, (viewport.height() - extent.height()) * 0.5,
                qreal(extent.width()), qreal(extent.height())};
    }
};

#ifdef ZML_USE_RHI
QWidget *createRhiWallpaper(QWidget *parent, const Scene &scene);
#endif

// One sibling behind the controls. Both paths sample the same source and
// window-relative rectangles. No widget screenshots or GPU readbacks.
class Wallpaper final : public QWidget {
public:
    Wallpaper(QWidget *host, QWidget *bar, QWidget *dock, QWidget *sidebar, QWidget *workspace,
              QWidget *guide = nullptr, QWidget *toggle = nullptr, QWidget *footer = nullptr,
              QWidget *controls = nullptr)
        : QWidget(host), bar(bar), panels{dock, sidebar, workspace, guide, toggle, footer, controls} {
        setObjectName("wallpaper");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(host->rect());
        lower();
        host->installEventFilter(this);
        bar->installEventFilter(this);
        // Scrolling moves the page container without moving its child controls.
        for (const auto &panel : panels)
            for (auto *w = panel.data(); w && w != host; w = w->parentWidget())
                w->installEventFilter(this);
        updateCards();
        sync();
#ifdef ZML_USE_RHI
        if (!scene.image.isNull() && qgetenv("ZML_RENDERER") != "cpu")
            gpu = createRhiWallpaper(this, scene);
        if (gpu) {
            gpu->setGeometry(rect());
            connect(gpu, &QObject::destroyed, this, [this] {
                gpu = nullptr;
                update();
            });
        }
#endif
        if (!gpu) qInfo("ZML wallpaper: CPU");
    }

    void setTransparency(int percent) {
        scene.opacity = (100 - qBound(0, percent, 100)) / 100.f;
        parentWidget()->setProperty(cardOpacity, scene.opacity);
        parentWidget()->update();
        sync();
    }

    void setImage(const QImage &image) {
        if (image.isNull() || image.cacheKey() == scene.image.cacheKey()) return;
        scene.image = image;
        original = blurred = barCache = {};
        updateCards();
        sync();
    }

    void setVisualEffect(VisualEffect effect) {
        if (scene.effect == effect) return;
        scene.effect = effect;
        updateCards();
        sync();
    }

    void sync() {
        scene.sky = parentWidget()->palette().window().color();
        scene.barHeight = bar ? bar->height() : 0;
        for (size_t i = 0; i < panels.size(); ++i) {
            const auto *panel = panels[i].data();
            auto &box = scene.panels[i];
            box = {};
            if (!panel || !parentWidget()->isAncestorOf(panel) || !panel->isVisibleTo(parentWidget()))
                continue;
            if (i == 2 && !panel->property("glass").toBool()) continue;
            box = QRect(panel->mapTo(parentWidget(), QPoint{}), panel->size());
            for (auto *w = panel->parentWidget(); w != parentWidget(); w = w->parentWidget())
                box &= QRect(w->mapTo(parentWidget(), QPoint{}), w->size());
        }
        if (gpu) gpu->update();
        else update();
    }

protected:
    bool eventFilter(QObject *target, QEvent *event) override {
        if (target == parentWidget() && event->type() == QEvent::Resize) {
            setGeometry(parentWidget()->rect());
            if (gpu) gpu->setGeometry(rect());
            updateCards();
        }
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::PaletteChange:
        case QEvent::DynamicPropertyChange:
            sync();
            break;
        default:
            break;
        }
        return false;
    }

    void paintEvent(QPaintEvent *) override {
        if (gpu || scene.image.isNull()) return;
        QPainter p(this);
        if (scene.solid()) {
            auto color = scene.image.pixelColor(0, 0);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            color.setAlphaF(scene.opacity);
            p.fillRect(rect(), color);
            return;
        }
        const auto target = scene.cover(size());
        if (original.isNull()) original = QPixmap::fromImage(scene.image);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        p.drawPixmap(target, original, original.rect());
        if (scene.effect == VisualEffect::Frosted) paintGlass(p, target);
        if (scene.effect == VisualEffect::Liquid) {
            const auto brush = parentWidget()->property(cardBackdrop).value<QBrush>();
            paintLiquid(p, QRectF(0, 0, width(), scene.barHeight), 0, brush);
            for (size_t i = 0; i < panels.size(); ++i)
                paintLiquid(p, scene.panels[i], Scene::radii[i], brush);
        }
        QLinearGradient shade(0, 0, 0, height());
        auto sky = scene.sky;
        sky.setAlpha(205);
        shade.setColorAt(0, sky);
        shade.setColorAt(.13, Qt::transparent);
        shade.setColorAt(.46, Qt::transparent);
        shade.setColorAt(.82, QColor(5,16,29,170));
        shade.setColorAt(1, QColor(5,16,29,235));
        p.fillRect(rect(), shade);
        if (scene.opacity < 1.f) {
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            p.fillRect(rect(), QColor::fromRgbF(0, 0, 0, scene.opacity));
        }
    }

private:
    void updateCards() {
        QBrush brush;
        if (!scene.solid() && scene.effect != VisualEffect::Off && !scene.image.isNull() && !size().isEmpty()) {
            const auto target = scene.cover(size());
            const QSize coarse = (target.size() / (scene.effect == VisualEffect::Liquid ? 2 : 32)).toSize().expandedTo({1, 1});
            if (blurred.size() != coarse) {
                blurred = QPixmap::fromImage(scene.image.scaled(coarse, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
                barCache = {};
            }
            brush = QBrush(blurred);
            QTransform transform;
            transform.translate(target.x(), target.y());
            transform.scale(target.width() / coarse.width(), target.height() / coarse.height());
            brush.setTransform(transform);
        }
        parentWidget()->setProperty(liquidBackdrop, scene.effect == VisualEffect::Liquid);
        parentWidget()->setProperty(cardBackdrop, brush);
        parentWidget()->update();
    }

    void paintGlass(QPainter &p, const QRectF &target) {
        QPainterPath glass;
        glass.setFillRule(Qt::WindingFill);
        // Fade into the clear wallpaper below the title bar.
        const int barSize = qMax(1, scene.barHeight);
        if (barCache.width() != width() || barCache.height() != barSize || cachedCover != target) {
            barCache = QPixmap(width(), barSize);
            barCache.fill(Qt::transparent);
            QPainter fade(&barCache);
            fade.setRenderHint(QPainter::SmoothPixmapTransform);
            fade.drawPixmap(target, blurred, blurred.rect());
            QLinearGradient alpha(0, 0, 0, barSize);
            alpha.setColorAt(0, Qt::black);
            alpha.setColorAt(1, Qt::transparent);
            fade.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            fade.fillRect(barCache.rect(), alpha);
            cachedCover = target;
        }
        p.drawPixmap(0, 0, barCache);
        for (size_t i = 0; i < panels.size(); ++i)
            if (!scene.panels[i].isEmpty()) glass.addRoundedRect(scene.panels[i], Scene::radii[i], Scene::radii[i]);
        p.save();
        p.setClipPath(glass);
        p.drawPixmap(target, blurred, blurred.rect());
        p.restore();
    }

    QPointer<QWidget> bar;
    std::array<QPointer<QWidget>, Scene::radii.size()> panels;
    Scene scene;
    QWidget *gpu = nullptr;
    QPixmap original, blurred, barCache;
    QRectF cachedCover;
};
} // namespace zml::render
