#pragma once
// API interna do kernel (usada por main.cpp e pelo simulador hospedeiro).
#include "../include/boot_info.hpp"
#include "../arch/hal.hpp"
#include "console.hpp"
#include "mm.hpp"
#include "sched.hpp"
#include "system.hpp"
#include "vfs.hpp"
#include "heap.hpp"
#include "fat.hpp"
#include "archive.hpp"
#include "audio/player.hpp"
#include "../ui/compositor.hpp"
#include "../ui/desktop.hpp"

void kernel_init(BootInfo* bi);
void kernel_step();
Compositor&         kernel_compositor();
void                kernel_panic_screen(const char* text);   // v1.3: tela de panico (arch chama com tudo parado)
DesktopEnvironment& kernel_desktop();
TaskScheduler&      kernel_scheduler();
OmniFS&             kernel_fs();
Console&            kernel_console();
SystemStats&        kernel_stats();
const DiskImportResult& kernel_disk_import();
MemoryManager&      kernel_mm();
audio::Player&      kernel_player();
Settings&           kernel_settings();

