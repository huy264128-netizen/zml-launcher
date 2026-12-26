#pragma once
#include "ModAssistant_p.hpp"

namespace zml::agent::detail {
void attachModTools(InstanceTarget &instance, ModUpdate::Target target,
                    ModServices services, mods::CheckJars check = nullptr);
}
