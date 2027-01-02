#include "Wallpaper_p.hpp"
#include <QFile>
#include <QGuiApplication>
#include <QRhiWidget>
#include <rhi/qrhi.h>
#include <rhi/qshader.h>
#include <cmath>
#include <memory>
#if defined(Q_OS_LINUX) && QT_CONFIG(opengl)
#include <QOpenGLContext>
#endif

namespace zml::render {
namespace {
struct Uniforms {
    float viewport[4];
    float crop[4];
    float panels[Scene::radii.size()][4];
    float radii[8];
    float sky[4];
    float background[4];
};
static_assert(sizeof(Uniforms) == 13 * 16);

QShader loadShader(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QShader::fromSerialized(file.readAll());
}

struct Resources {
    QRhi *device = nullptr;
    qint64 imageKey = 0;
    std::unique_ptr<QRhiTexture> image;
    std::unique_ptr<QRhiSampler> sampler;
    std::unique_ptr<QRhiBuffer> buffer;
    std::unique_ptr<QRhiShaderResourceBindings> bindings;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;
};

class RhiWallpaper final : public QRhiWidget {
public:
    RhiWallpaper(QWidget *parent, const Scene &scene, Api api)
        : QRhiWidget(parent), scene(scene) {
        setApi(api);
        setObjectName("rhiWallpaper");
        connect(this, &QRhiWidget::renderFailed, this, [this] { fallback("render target"); });
    }

    ~RhiWallpaper() override { releaseResources(); }

private:
    void fallback(const char *reason) {
        if (failed) return;
        failed = true;
        qWarning("ZML wallpaper: RHI failed (%s), switching to CPU", reason);
        // Defer removal until Qt finishes the current composition cycle.
        deleteLater();
    }

    void releaseResources() override { resources.reset(); }

    void initialize(QRhiCommandBuffer *cb) override {
        if (failed) return;
        if (!rhi() || !renderTarget()) return fallback("device");
        if (resources && resources->device == rhi()) return;
        releaseResources();
        auto vertex = loadShader(":/render/wallpaper.vert.qsb");
        auto fragment = loadShader(":/render/wallpaper.frag.qsb");
        if (!vertex.isValid() || !fragment.isValid()) return fallback("shaders");

        auto r = std::make_unique<Resources>();
        r->imageKey = scene.image.cacheKey();
        r->device = rhi();
        r->image.reset(rhi()->newTexture(QRhiTexture::RGBA8, scene.image.size(), 1,
                           QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
        r->sampler.reset(rhi()->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                                           QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        r->buffer.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Uniforms)));
        if (!r->image->create() || !r->sampler->create() || !r->buffer->create())
            return fallback("wallpaper texture or uniforms");

        using Binding = QRhiShaderResourceBinding;
        r->bindings.reset(rhi()->newShaderResourceBindings());
        r->bindings->setBindings({
            Binding::uniformBuffer(0, Binding::VertexStage | Binding::FragmentStage, r->buffer.get()),
            Binding::sampledTexture(1, Binding::FragmentStage, r->image.get(), r->sampler.get())
        });
        if (!r->bindings->create()) return fallback("resource bindings");
        r->pipeline.reset(rhi()->newGraphicsPipeline());
        r->pipeline->setShaderStages({{QRhiShaderStage::Vertex, vertex}, {QRhiShaderStage::Fragment, fragment}});
        r->pipeline->setShaderResourceBindings(r->bindings.get());
        r->pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        if (!r->pipeline->create()) return fallback("graphics pipeline");

        auto *upload = rhi()->nextResourceUpdateBatch();
        upload->uploadTexture(r->image.get(), scene.image.convertToFormat(QImage::Format_RGBA8888));
        upload->generateMips(r->image.get());
        cb->resourceUpdate(upload);
        resources = std::move(r);
        qInfo() << "ZML wallpaper: RHI" << rhi()->backendName() << rhi()->driverInfo().deviceName;
    }

    void render(QRhiCommandBuffer *cb) override {
        if (failed || !resources || size().isEmpty()) return;
        if (resources->imageKey != scene.image.cacheKey()) {
            releaseResources();
            initialize(cb);
            if (!resources) return;
        }
        const auto cover = scene.cover(size());
        const auto pixels = renderTarget()->pixelSize();
        const float scale = float(scene.image.width() / cover.width());
        Uniforms data{
            {float(width()), float(height()), rhi()->isYUpInNDC() ? -1.f : 1.f,
             std::max(0.f, std::log2(20.f * scale))},
            {float(width()/cover.width()), float(height()/cover.height()),
             float(-cover.x()/cover.width()), float(-cover.y()/cover.height())},
            {}, {},
            {scene.sky.redF(), scene.sky.greenF(), scene.sky.blueF(), scene.effect != VisualEffect::Off ? float(qMax(1, scene.barHeight)) : 0.f},
            {scene.opacity, scene.solid() ? 1.f : 0.f, 0.f, 0.f}
        };
        for (size_t i = 0; i < scene.panels.size(); ++i) {
            const auto &box = scene.panels[i];
            data.radii[i] = float(Scene::radii[i]);
            data.panels[i][0] = float(box.x());
            data.panels[i][1] = float(box.y());
            data.panels[i][2] = float(box.width());
            data.panels[i][3] = float(box.height());
        }
        // The eighth radius slot is unused by the seven panels.
        data.radii[7] = scene.effect == VisualEffect::Liquid ? 1.f : 0.f;
        auto *updates = rhi()->nextResourceUpdateBatch();
        updates->updateDynamicBuffer(resources->buffer.get(), 0, sizeof(data), &data);
        cb->beginPass(renderTarget(), Qt::black, {1.0f, 0}, updates);
        cb->setGraphicsPipeline(resources->pipeline.get());
        cb->setViewport({0, 0, float(pixels.width()), float(pixels.height())});
        cb->setShaderResources();
        cb->draw(3);
        cb->endPass();
    }

    const Scene &scene;
    std::unique_ptr<Resources> resources;
    bool failed = false;
};
} // namespace

QWidget *createRhiWallpaper(QWidget *parent, const Scene &scene) {
    const auto platform = QGuiApplication::platformName();
    if (platform == "offscreen" || platform == "minimal") return nullptr;
#ifdef Q_OS_WIN
    return new RhiWallpaper(parent, scene, QRhiWidget::Api::Direct3D11);
#elif QT_CONFIG(opengl)
    // Probe before enabling accelerated composition for the entire window.
    QOpenGLContext context;
    if (!context.create()) return nullptr;
    const auto version = context.format().version();
    if (version < (context.isOpenGLES() ? std::pair{3, 0} : std::pair{3, 2})) return nullptr;
    return new RhiWallpaper(parent, scene, QRhiWidget::Api::OpenGL);
#else
    return nullptr;
#endif
}
} // namespace zml::render
