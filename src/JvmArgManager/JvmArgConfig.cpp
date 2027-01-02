#include "JvmArgManager/JvmArgConfig.hpp"
#include "AppContext/ConfigManager.hpp"

void JvmArgConfig::configureConfig(ArrayConfigManager<JvmArgConfig> &manager) {
  manager.bindOptionalString("blocked", &JvmArgConfig::blocked);
  manager.bind("arguments", &JvmArgConfig::arguments);
}
