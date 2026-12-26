#pragma once
#include "Agent/InstanceTools.hpp"
#include "ModUpdate/UpdatePlan.hpp"

namespace zml::agent::detail {
void attachModTools(InstanceTarget &instance, ModUpdate::Target target,
                    ModServices services);
}
