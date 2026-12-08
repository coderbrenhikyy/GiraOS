#pragma once
// Ponte entre o Goose e o agente GiraLink (definido em kernel/main.cpp).
// Declarado aqui (e nao em kernel/kernel.hpp) para o Goose usar sem ciclo
// de include: kernel/kernel.hpp inclui ui/desktop.hpp, que inclui isto.
#include "status.hpp"

const giralink::AgentStatus& kernel_giralink_status();
void kernel_giralink_kill();
void kernel_giralink_enable();
bool kernel_giralink_ready();
