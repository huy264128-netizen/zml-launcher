#include "GameInstance/dotMinecraft.hpp"
#include "GameRunner/OfflineLaunchController.hpp"

void DotMinecraft::launchInstance(const Instance &instance, const Profile &profile,
                                 OfflineLaunchController &controller, GameInstaller &installer) const {
    controller.startInstance(*this, instance, profile, installer);
}
