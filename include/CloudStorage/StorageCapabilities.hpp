#pragma once

#include <QDateTime>
#include <QDeadlineTimer>
#include <QMap>
#include <QSet>
#include <QUuid>
#include <optional>

namespace zml::storage {

enum class Capability {
    List, Download, Upload, Remove, MakeDirectory,
    RangeDownload, ResumableUpload, ServerSideCopy, AtomicRename,
    ConditionalWrite, RemoteChecksum, QuotaQuery, CaseSensitive
};

// 缺少响应信息与明确不支持有区别。声明的能力仍可能因文件权限而失败。
enum class Support { Unknown, Unsupported, Advertised, Verified };

struct StorageRequirements {
    QSet<Capability> required;
    QSet<Capability> preferred;
};

struct StoragePlan {
    QSet<Capability> enabled;
    QSet<Capability> missing;
    QSet<Capability> fallback;

    [[nodiscard]] bool ready() const { return missing.isEmpty(); }
    [[nodiscard]] bool allows(Capability feature) const { return ready() && enabled.contains(feature); }
};

struct StorageCapabilities {
    QUuid accountId;
    QUuid checkId;
    QDateTime checkedAt;
    QDeadlineTimer expiry{QDeadlineTimer::Forever};
    QMap<Capability, Support> features;
    std::optional<quint64> availableBytes;

    [[nodiscard]] Support support(Capability feature) const {
        return expiry.hasExpired() ? Support::Unknown : features.value(feature, Support::Unknown);
    }
    [[nodiscard]] StoragePlan negotiate(const StorageRequirements &requirements) const;
};

} // namespace zml::storage
