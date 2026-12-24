#include "CloudStorage/StorageCapabilities.hpp"

namespace zml::storage {

StoragePlan StorageCapabilities::negotiate(const StorageRequirements &requirements) const {
    StoragePlan plan;
    const auto usable = [this](Capability feature) {
        const auto state = support(feature);
        // 这些假设一旦出错就可能覆盖其他设备的数据，不能仅依赖服务声明。
        if (feature == Capability::ConditionalWrite || feature == Capability::AtomicRename ||
            feature == Capability::CaseSensitive)
            return state == Support::Verified;
        return state == Support::Verified || state == Support::Advertised;
    };
    for (const auto feature : requirements.required | requirements.preferred) {
        bool available = usable(feature);
        if (feature == Capability::RangeDownload)
            available &= usable(Capability::Download);
        if (feature == Capability::ResumableUpload || feature == Capability::ConditionalWrite)
            available &= usable(Capability::Upload);
        if (available)
            plan.enabled.insert(feature);
        else if (requirements.required.contains(feature))
            plan.missing.insert(feature);
        else
            plan.fallback.insert(feature);
    }
    return plan;
}

} // namespace zml::storage
