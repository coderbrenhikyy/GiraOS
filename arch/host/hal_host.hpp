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
uint32_t host_boot_deletes();
const char* host_last_boot_write();
const char* host_last_boot_delete();
void     host_set_boot_write_fail(bool fail);
namespace vnet { struct Bench; }
vnet::Bench& host_vnet();     // virtio-net + roteador virtual usados pelo kernel no simulador
// GOP.Blt simulado: destino das copias de hal::fb_blt (nullptr desliga).
void     host_set_blt_target(uint32_t* buf, uint32_t stride_px, uint32_t w, uint32_t h);
uint32_t host_blt_calls();
uint64_t host_blt_pixels();

