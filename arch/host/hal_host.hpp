#pragma once
#include "../hal.hpp"

// Controles exclusivos do simulador hospedeiro.
void     host_push(const InputEvent& e);
void     host_advance_us(uint64_t us);
uint64_t host_now_us();
uint64_t host_serial_bytes();
uint32_t host_reboot_requests();
uint64_t host_audio_frames();
uint32_t host_audio_peak();
uint64_t host_boot_writes();
namespace vnet { struct Bench; }
vnet::Bench& host_vnet();     // virtio-net + roteador virtual usados pelo kernel no simulador
