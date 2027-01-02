#include "Account/SkinService.hpp"
#include "GameInstance/LaunchPlan.hpp"
#include "IO/LimitedHttp.hpp"
#include <QBuffer>
#include <QHttpMultiPart>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace {
bool validSize(QSize size) {
    return size == QSize(64, 64) || size == QSize(64, 32);
}

// 只复制像素，移除本地文件中的注释、描述和颜色配置等附加信息。
QImage pixels(const QImage &image) {
    const auto rgba = image.convertToFormat(QImage::Format_RGBA8888);
    return QImage(rgba.constBits(), rgba.width(), rgba.height(), rgba.bytesPerLine(), rgba.format()).copy();
}

QString failure(const zml::http::Response &response, bool texture) {
    if (response.tooLarge) return QObject::tr("皮肤服务响应过大，已停止读取。");
    if (response.status >= 300 && response.status < 400)
        return QObject::tr("皮肤服务返回了重定向，已停止请求。");
    if (response.status == 429) return QObject::tr("请求过于频繁，请稍后再试。");
    if (!texture) {
        if (response.status == 401) return QObject::tr("登录已过期。请在「游戏账号」中点击「刷新登录」或重新登录。");
        if (response.status == 403) return QObject::tr("Minecraft Services 未授权此操作，请检查账号权限或在官网管理皮肤。");
        if (response.status == 400) return QObject::tr("Minecraft Services 拒绝了请求，请检查皮肤格式和模型。");
    }
    return response.status ? QObject::tr("皮肤请求失败（HTTP %1），请稍后重试。").arg(response.status)
                           : QObject::tr("无法连接皮肤服务，请检查网络和证书。");
}
}

std::expected<QImage, QString> SkinService::decode(const QByteArray &png) {
    const auto invalid = std::unexpected(tr("请选择 64×64 或 64×32 的 PNG 皮肤，文件不超过 256 KiB。"));
    if (png.isEmpty() || png.size() > maxPngSize || !png.startsWith("\x89PNG\r\n\x1a\n")) return invalid;
    QBuffer buffer;
    buffer.setData(png);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "png");
    reader.setAutoDetectImageFormat(false);
    if (!validSize(reader.size())) return invalid;
    const auto image = reader.read();
    if (image.isNull() || !validSize(image.size())) return invalid;
    return pixels(image);
}

QUrl SkinService::endpoint(const QString &host, const QString &path) const {
#ifdef ZML_AUTH_TESTS
    if (testPort) return QUrl(QString("http://127.0.0.1:%1").arg(testPort) + path);
#endif
    return QUrl("https://" + host + path);
}

void SkinService::load(const LaunchAccount &account) {
    send(Operation::Read, account);
}

void SkinService::upload(const LaunchAccount &account, const QImage &image, bool slim) {
    if (!validSize(image.size()) || (slim && image.height() == 32))
        return emit failed(tr("请使用 64×64 的 PNG。旧版 64×32 皮肤仅支持经典模型。"));
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    if (!pixels(image).save(&buffer, "png")) return emit failed(tr("无法编码 PNG 皮肤。"));
    send(Operation::Upload, account, buffer.data(), slim);
}

void SkinService::reset(const LaunchAccount &account) {
    send(Operation::Reset, account);
}

void SkinService::cancel() {
    zml::http::cancel(reply, this);
}

void SkinService::send(Operation operation, const LaunchAccount &account, const QByteArray &png, bool slim) {
    if (reply) return;
    if (!account.isVerified()) return emit failed(tr("请刷新微软账号并验证 Java 版游戏所有权。"));
    QString path = "/minecraft/profile";
    if (operation == Operation::Upload) path += "/skins";
    if (operation == Operation::Reset) path += "/skins/active";
    auto request = zml::http::request(endpoint("api.minecraftservices.com", path));
    request.setRawHeader("Authorization", "Bearer " + account.accessToken.toUtf8());
    request.setRawHeader("Accept", "application/json");
    if (operation == Operation::Read) {
        reply = network.get(request);
    } else if (operation == Operation::Reset) {
        reply = network.deleteResource(request);
    } else {
        auto *form = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        QHttpPart variant;
        variant.setRawHeader("Content-Disposition", R"(form-data; name="variant")");
        variant.setBody(slim ? "slim" : "classic");
        form->append(variant);
        QHttpPart file;
        file.setRawHeader("Content-Disposition", R"(form-data; name="file"; filename="skin.png")");
        file.setRawHeader("Content-Type", "image/png");
        file.setBody(png);
        form->append(file);
        reply = network.post(request, form);
        form->setParent(reply);
    }
    zml::http::receive(reply, this, 128 * 1024, [this, operation, uuid = account.uuid](const auto &response) {
        reply = nullptr;
        if (!response.ok()) return emit failed(failure(response, false));
        const auto profile = QJsonDocument::fromJson(response.body).object();
        if (operation != Operation::Read && response.status == 204 && response.body.isEmpty())
            return emit changed(operation == Operation::Reset);
        if (profile.value("id").toString().compare(uuid.toString(QUuid::Id128), Qt::CaseInsensitive) != 0)
            return emit failed(tr("未能确认返回的玩家资料，请重新读取当前皮肤。"));
        if (operation == Operation::Read) loadTexture(profile.value("skins"));
        else emit changed(operation == Operation::Reset);
    });
}

void SkinService::loadTexture(const QJsonValue &skins) {
    if (reply) return;
    if (!skins.isArray()) return emit failed(tr("玩家资料中没有有效的皮肤列表。"));
    for (const auto &item : skins.toArray()) {
        const auto skin = item.toObject();
        if (skin.value("state").toString() != "ACTIVE") continue;
        // 兼容资料中历史的 http 链接。只按材质 ID 重建官方 HTTPS 地址，不转发令牌。
        static const QRegularExpression texture(QStringLiteral(
            "\\Ahttps?://textures\\.minecraft\\.net/texture/([0-9a-fA-F]{32,64})\\z"));
        const auto match = texture.match(skin.value("url").toString());
        const auto variant = skin.value("variant").toString();
        if (!match.hasMatch() || (variant != "SLIM" && variant != "CLASSIC"))
            return emit failed(tr("皮肤地址或模型无效，已停止读取。"));
        reply = network.get(zml::http::request(endpoint("textures.minecraft.net", "/texture/" + match.captured(1))));
        zml::http::receive(reply, this, maxPngSize, [this, slim = variant == "SLIM"](const auto &response) {
            reply = nullptr;
            if (!response.ok()) return emit failed(failure(response, true));
            auto image = decode(response.body);
            if (!image || (slim && image->height() == 32))
                return emit failed(tr("官方材质未返回有效的皮肤 PNG。"));
            emit loaded(*image, slim);
        });
        return;
    }
    emit loaded({}, false);
}
