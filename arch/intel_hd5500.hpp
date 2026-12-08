#pragma once
// GiraOS Elite v4.1 — Driver Nativo Intel HD Graphics 5500 (Broadwell GT2 — PCI 8086:1616)
//
// Recursos implementados:
//   - Deteccao PCI de GPUs Intel Broadwell (HD 5500 0x1616, HD 5300 0x161E, HD 5600 0x1612, HD 6000 0x1626)
//   - Modesetting nativo proprio: saida interna eDP/LVDS (1366x768 / 1920x1080 @ 60Hz) e externa HDMI
//   - Framebuffer linear 32bpp XRGB8888 (stride alinhado a 64 bytes — exigencia Display Engine Gen8)
//   - Cursor por hardware 64x64 ARGB (registradores CURCNTR_A 0x70080, CURBASE_A 0x70084, CURPOS_A 0x70088)
//   - "Aceleracao 2D BLT" freestanding: fill_rect e copy_rect com protecao contra overflow e sobreposicao
//
// HONESTIDADE (frente GPU-HD5500, 2026-12-08 — ler antes de afirmar aceleracao):
//   - blt_fill/blt_copy/blt_upload SAO LOOPS DA CPU sobre o framebuffer linear. NENHUM
//     registrador do motor BLT da GPU (ring de comandos / BLT_*) e programado aqui. O
//     nome "BLT" e historico; o que existe e 2D por driver com clipping e protecao
//     contra overflow, executado pela CPU. O motor BLT real e trabalho futuro (pendencia
//     P-BLT; requer PRM Broadwell Vol. 10 + validacao no 5558 real via GiraLink).
//   - set_mode NAO programa PLL/DPLL, transcoder, watermarks nem link training do eDP,
//     e NAO aguarda vblank. Ele apenas reprograma pipe/plano/porta por RMW, na hipotese
//     (NAO VERIFICADA no 5558 real) de que o firmware deixou o pipe com clock e o link
//     eDP treinado.
//   - A verificacao pos-escrita (verify_mode) confere que os registradores aceitaram
//     os valores (PIPEACONF enable, DSPACNTR COMPLETO, DSPASURF, DSPASTRIDE e o bit
//     de enable da porta eDP/HDMI lido de volta). Isso NAO prova imagem no painel:
//     um pipe sem clock aceita escritas e devolve os valores na leitura. A prova de
//     clock e o contador de quadros (REG_PIPEFRAME_A 0x70040, que so avanca quando o
//     pipe varre — tecnica do driver i915, intel_wait_for_pipe_scanline_moving):
//     o bring-up so aceita o modo nativo quando o contador MUDA apos o modeset; se
//     ele ficar parado, o bring-up falha para o GOP (CLOCK_NOT_RUNNING). O endereco
//     0x70040 vem do i915 (referencia), nao do PRM Broadwell Vol. 2c — se ele estiver
//     errado no 5558 real, o contador lera estatico e o bring-up caira para o GOP
//     (falha segura, nunca tela preta). R-5 mitigado, NAO fechado: so a validacao no
//     5558 real via GiraLink (leitura ao vivo do contador + evidencia visual) o fecha.
//   - O formato DSPACNTR 0x6<<26 (32bpp XRGB8888) foi CONFIRMADO nesta frente contra
//     o driver i915 de referencia (DISPPLANE_PIXFORMAT_MASK 0xf<<26,
//     DISPPLANE_BGRX888 0x6<<26; DDI_BUF_CTL_A/B 0x64000/0x64100 com ENABLE bit 31).
//     P-PRM (formato) RESOLVIDA. Segue aberta P-PRM-STRIDE: o alinhamento de stride
//     em 64 bytes nao foi confirmado contra o PRM; por isso o bring-up aceita o
//     stride do firmware (lido de DSPASTRIDE antes do modeset) quando o stride
//     alinhado nao cabe no GOP — o firmware JA varre com esse stride neste boot.
//   - init() exige fb_bytes (tamanho real do framebuffer); init com fb_bytes == 0
//     e recusado (G-14). Com o tamanho conhecido, blt_fill/blt_copy/blt_upload nunca
//     escrevem fora do buffer. O caminho de boot sempre passa o tamanho do GOP (R-3).
//   - set_mode SALVA o estado do display (PIPEACONF/DSPACNTR/DSPASTRIDE/DSPASURF/
//     porta eDP/HDMI/CURCNTR/CURBASE/CURPOS) ANTES da primeira escrita e o RESTAURA
//     em qualquer falha (verificacao reprovada, leitura morta, clock parado). O
//     fallback GOP restaura registradores, nao so flags em RAM (F-01/P0-1).
//   - mode_verified() so e true quando o ULTIMO set_mode() passou na verificacao;
//     apos qualquer recusa ele e false, mesmo que o modo anterior continue
//     programado no hardware (P2-2). O chamador deve usar o retorno de set_mode().

#include <stdint.h>
#include <stddef.h>

namespace intel_gpu {

inline constexpr uint16_t PCI_VENDOR_INTEL = 0x8086u;
inline constexpr uint16_t DEV_BDW_HD5500   = 0x1616u; // Dell Inspiron 15 5558 (Core i3-5005U)
inline constexpr uint16_t DEV_BDW_HD5300   = 0x161Eu;
inline constexpr uint16_t DEV_BDW_HD5600   = 0x1612u;
inline constexpr uint16_t DEV_BDW_HD6000   = 0x1626u;

// Registradores Display Engine Intel Gen8 (Broadwell PRM Vol. 2c)
inline constexpr uint32_t REG_PIPEACONF    = 0x70008u;
inline constexpr uint32_t REG_DSPACNTR     = 0x70180u;
inline constexpr uint32_t REG_DSPASTRIDE   = 0x70188u;
inline constexpr uint32_t REG_DSPASURF     = 0x7019Cu;
inline constexpr uint32_t REG_CURCNTR_A    = 0x70080u;
inline constexpr uint32_t REG_CURBASE_A    = 0x70084u;
inline constexpr uint32_t REG_CURPOS_A     = 0x70088u;
inline constexpr uint32_t REG_PORT_HDMI_B  = 0x64100u; // Gen8 Broadwell DDI_BUF_CTL_B
inline constexpr uint32_t REG_PORT_EDP_A   = 0x64000u;
inline constexpr uint32_t REG_PIPEFRAME_A  = 0x70040u; // contador de quadros do pipe A (i915:
// PIPEAFRAMEHIGH; so avanca quando o pipe varre — prova de clock, ver F-02)
inline constexpr uint32_t PIPEFRAME_MASK   = 0x0000FFFFu; // i915: PIPE_FRAME_HIGH_MASK
// Valor COMPLETO programado em DSPACNTR: enable + formato BGRX888 32bpp
// (i915: DISPPLANE_BGRX888 0x6<<26, mascara 0xf<<26). verify_mode() confere
// o valor inteiro, nao so o bit de enable (F-02).
inline constexpr uint32_t DSPACNTR_MODE    = 0x80000000u | (0x6u << 26);

// Estado do display salvo antes do modeset e restaurado em qualquer falha
// (F-01/P0-1): sao os registradores que o modeset toca, mais o cursor.
// `valid` so e true quando todas as leituras voltaram com valores reais
// (nenhum 0xFFFFFFFF); sem ele, restaurar escreveria lixo no hardware.
struct DisplayState {
    uint32_t pipeaconf = 0;
    uint32_t dspacntr = 0;
    uint32_t dspastride = 0;
    uint32_t dspasurf = 0;
    uint32_t port_edp = 0;
    uint32_t port_hdmi = 0;
    uint32_t curcntr = 0;
    uint32_t curbase = 0;
    uint32_t curpos = 0;
    bool valid = false;
};

struct MmioOps {
    void* ctx = nullptr;
    uint32_t (*rd32)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr32)(void* ctx, uint32_t reg, uint32_t val) = nullptr;
};

enum class OutputConnector : uint8_t { EDP_INTERNAL = 0, HDMI_EXTERNAL = 1 };

struct DisplayMode {
    uint32_t width = 1366;
    uint32_t height = 768;
    uint32_t refresh_hz = 60;
    uint32_t stride_bytes = 0; // alinhado a 64 bytes
    OutputConnector connector = OutputConnector::EDP_INTERNAL;
};

struct HwCursor {
    bool     enabled = false;
    int32_t  x = 0;
    int32_t  y = 0;
    uint32_t phys_addr = 0;
    uint32_t pixels[64 * 64]{}; // 64x64 ARGB8888
};

class BroadwellGpu {
public:
    static bool is_supported_pci(uint16_t vendor, uint16_t device) {
        if (vendor != PCI_VENDOR_INTEL) return false;
        return device == DEV_BDW_HD5500 || device == DEV_BDW_HD5300 ||
               device == DEV_BDW_HD5600 || device == DEV_BDW_HD6000;
    }

    // fb_bytes: tamanho real do framebuffer apontado por fb_ptr. OBRIGATORIO
    // (G-14): init com fb_bytes == 0 e recusado — sem o tamanho, o clipping
    // seria so contra o modo e um modo maior que o buffer escreveria fora dele.
    // O boot sempre passa o tamanho do GOP. Re-inicializar reseta TODO o estado
    // (modo, cursor, flags de conector, estado salvo, contadores) — um segundo
    // init() sem set_mode() nunca reusa o modo do init anterior (G-06).
    bool init(uint16_t vendor, uint16_t device, const MmioOps& mmio, uint32_t* fb_ptr, uint32_t fb_phys,
              uint64_t fb_bytes = 0) {
        reset_state();
        if (!is_supported_pci(vendor, device) || !mmio.rd32 || !mmio.wr32 || !fb_ptr || fb_bytes == 0u) return false;
        device_id_ = device;
        mmio_ = mmio;
        fb_ = fb_ptr;
        fb_phys_ = fb_phys;
        fb_bytes_ = fb_bytes;
        ready_ = true;
        return true;
    }

    // Desliga o driver (ex.: fallback GOP apos falha de modeset). ready() volta a
    // false para que nenhum outro componente trate o driver como ativo, e TODO
    // o estado e resetado (G-06): modo, cursor, fb, flags e estado salvo nao
    // sobrevivem ao shutdown — os acessores nao devolvem estado obsoleto.
    // Nao escreve em registradores: a restauracao do hardware e feita por
    // restore_display_state(), chamada antes pelo caminho de fallback.
    void shutdown() {
        reset_state();
    }

    // Le o estado atual do display para `saved_`. Devolve false (e marca o
    // estado como invalido) quando o MMIO nao responde (qualquer leitura
    // 0xFFFFFFFF) ou o driver nao esta pronto. Chamar ANTES da primeira
    // escrita do modeset; restore_display_state() devolve esses valores.
    bool save_display_state() {
        saved_ = DisplayState{};
        if (!ready_) return false;
        saved_.pipeaconf = mmio_.rd32(mmio_.ctx, REG_PIPEACONF);
        saved_.dspacntr = mmio_.rd32(mmio_.ctx, REG_DSPACNTR);
        saved_.dspastride = mmio_.rd32(mmio_.ctx, REG_DSPASTRIDE);
        saved_.dspasurf = mmio_.rd32(mmio_.ctx, REG_DSPASURF);
        saved_.port_edp = mmio_.rd32(mmio_.ctx, REG_PORT_EDP_A);
        saved_.port_hdmi = mmio_.rd32(mmio_.ctx, REG_PORT_HDMI_B);
        saved_.curcntr = mmio_.rd32(mmio_.ctx, REG_CURCNTR_A);
        saved_.curbase = mmio_.rd32(mmio_.ctx, REG_CURBASE_A);
        saved_.curpos = mmio_.rd32(mmio_.ctx, REG_CURPOS_A);
        // Leitura morta = falha: o MMIO devolve 0xFFFFFFFF em TUDO quando
        // desconectado. O check cobre so os registradores do caminho de
        // video (PIPEACONF/DSPACNTR/DSPASTRIDE/DSPASURF/portas): CURPOS,
        // CURBASE e CURCNTR NAO entram — CURPOS pode valer legitimamente
        // 0xFFFFFFFF (cursor em (-32767,-32767) na codificacao
        // sinal-magnitude do CURPOS_A) e os tres so sao reescritos verbatim
        // na restauracao, nunca usados em RMW. Incluir o CURPOS no check
        // fazia todo set_mode() abortar depois de mover o cursor para
        // (-32767,-32767) (bug real, achado pelo teste G-03).
        if (saved_.pipeaconf == 0xFFFFFFFFu || saved_.dspacntr == 0xFFFFFFFFu ||
            saved_.dspastride == 0xFFFFFFFFu || saved_.dspasurf == 0xFFFFFFFFu ||
            saved_.port_edp == 0xFFFFFFFFu || saved_.port_hdmi == 0xFFFFFFFFu) {
            saved_ = DisplayState{};
            return false;
        }
        saved_.valid = true;
        return true;
    }

    // Reescreve o estado salvo por save_display_state() (F-01). Devolve false
    // e nao escreve nada quando nao ha estado valido (nunca escreve valores
    // lidos de um MMIO morto). Tambem desliga o cursor se o estado salvo o
    // tinha desligado (CURCNTR salvo). Idempotente.
    bool restore_display_state() {
        if (!saved_.valid || !ready_) return false;
        mmio_.wr32(mmio_.ctx, REG_CURCNTR_A, saved_.curcntr);
        mmio_.wr32(mmio_.ctx, REG_CURBASE_A, saved_.curbase);
        mmio_.wr32(mmio_.ctx, REG_CURPOS_A, saved_.curpos);
        mmio_.wr32(mmio_.ctx, REG_PIPEACONF, saved_.pipeaconf);
        mmio_.wr32(mmio_.ctx, REG_DSPASTRIDE, saved_.dspastride);
        mmio_.wr32(mmio_.ctx, REG_DSPACNTR, saved_.dspacntr);
        mmio_.wr32(mmio_.ctx, REG_DSPASURF, saved_.dspasurf);
        mmio_.wr32(mmio_.ctx, REG_PORT_EDP_A, saved_.port_edp);
        mmio_.wr32(mmio_.ctx, REG_PORT_HDMI_B, saved_.port_hdmi);
        return true;
    }
    const DisplayState& saved_state() const { return saved_; }

    // Le o contador de quadros do pipe A (bits 15:0 de PIPEFRAME). Devolve
    // false quando o MMIO nao responde. O contador so avanca quando o pipe
    // esta varrendo (tem clock e esta ativo); parado = pipe sem clock ou
    // desligado. O bring-up usa duas leituras separadas por uma espera para
    // provar o clock (F-02). Se o endereco estiver errado no hardware real,
    // as leituras voltam estaticas e o bring-up cai para o GOP (falha segura).
    bool pipe_frame(uint32_t& out) const {
        if (!ready_) return false;
        const uint32_t v = mmio_.rd32(mmio_.ctx, REG_PIPEFRAME_A);
        if (v == 0xFFFFFFFFu) return false;
        out = v & PIPEFRAME_MASK;
        return true;
    }

    // stride_override: stride em bytes a programar em DSPASTRIDE (0 = o
    // alinhado a 64 bytes). O bring-up passa o stride do firmware quando o
    // alinhado nao cabe no GOP (F-04); o valor tem que ser multiplo de 4 e
    // caber no framebuffer (R-3), senao o modo e recusado.
    bool set_mode(uint32_t width, uint32_t height, uint32_t refresh_hz, OutputConnector conn,
                  uint32_t stride_override = 0) {
        // P2-2: mode_verified_ so vale para o ULTIMO set_mode(); qualquer
        // recusa abaixo o zera — mesmo que o modo anterior continue no hardware.
        mode_verified_ = false;
        if (!ready_ || width == 0 || height == 0 || refresh_hz < 60u) return false;
        // Limite realista de banda DDR3L do HD 5500: ate 3840x2160@60Hz (HDMI/DP) ou painel nativo eDP
        if (width > 3840u || height > 2160u) return false;
        const uint32_t stride = stride_override != 0u ? stride_override : (((width * 4u) + 63u) & ~63u);
        if (stride_override != 0u && (stride_override % 4u != 0u || stride_override < width * 4u)) return false;
        // R-3: o modo pedido tem que caber no framebuffer real.
        if (fb_bytes_ != 0u && static_cast<uint64_t>(height) * stride > fb_bytes_) return false;
        // F-01 + F-03: salva o estado ANTES de escrever; se o MMIO estiver
        // morto (leitura 0xFFFFFFFF), aborta SEM ESCREVER NADA — nunca escreve
        // 0xFFFFFFFF em PIPEACONF ou na porta por RMW sobre leitura morta.
        const DisplayMode old_mode = mode_;
        if (!save_display_state()) return false;
        mode_.width = width;
        mode_.height = height;
        mode_.refresh_hz = refresh_hz;
        mode_.connector = conn;
        mode_.stride_bytes = stride;

        // Programa Pipe A + Plane A no Display Engine Gen8 (read-modify-write preserva bits do firmware)
        const uint32_t pipe_cfg = mmio_.rd32(mmio_.ctx, REG_PIPEACONF);
        mmio_.wr32(mmio_.ctx, REG_PIPEACONF, pipe_cfg | 0x80000000u); // Pipe Enable
        mmio_.wr32(mmio_.ctx, REG_DSPASTRIDE, mode_.stride_bytes);
        mmio_.wr32(mmio_.ctx, REG_DSPACNTR, DSPACNTR_MODE); // Enable + 32bpp XRGB8888 (0x6<<26, confirmado via i915)
        mmio_.wr32(mmio_.ctx, REG_DSPASURF, fb_phys_);

        if (conn == OutputConnector::EDP_INTERNAL) {
            const uint32_t edp_cfg = mmio_.rd32(mmio_.ctx, REG_PORT_EDP_A);
            mmio_.wr32(mmio_.ctx, REG_PORT_EDP_A, edp_cfg | 0x80000000u);
            edp_active_ = true;
            // G-11: um so pipe — desliga a porta anterior e limpa a flag dela.
            // Um segundo set_mode() com outro conector nao deixa as duas portas ligadas.
            const uint32_t hdmi_cfg = mmio_.rd32(mmio_.ctx, REG_PORT_HDMI_B);
            mmio_.wr32(mmio_.ctx, REG_PORT_HDMI_B, hdmi_cfg & ~0x80000000u);
            hdmi_active_ = false;
        } else {
            const uint32_t hdmi_cfg = mmio_.rd32(mmio_.ctx, REG_PORT_HDMI_B);
            mmio_.wr32(mmio_.ctx, REG_PORT_HDMI_B, hdmi_cfg | 0x80000000u);
            hdmi_active_ = true;
            const uint32_t edp_cfg = mmio_.rd32(mmio_.ctx, REG_PORT_EDP_A);
            mmio_.wr32(mmio_.ctx, REG_PORT_EDP_A, edp_cfg & ~0x80000000u);
            edp_active_ = false;
        }
        // Verificacao pos-escrita (R-1): o hardware pode ignorar escritas (MMIO
        // desconectado, pipe sem clock, BAR errado). Le de volta os bits de enable,
        // o valor COMPLETO de DSPACNTR e o enable da porta; qualquer divergencia
        // ou 0xFFFFFFFF = falha — e o estado salvo e RESTAURADO antes de retornar
        // (F-01). ISSO NAO PROVA IMAGEM NO PAINEL: a prova de clock e o contador
        // de quadros (pipe_frame), usado pelo bring-up — ver cabecalho (R-5).
        mode_verified_ = verify_mode();
        if (!mode_verified_) {
            restore_display_state();
            mode_ = old_mode;
            return false;
        }
        return true;
    }

    // Le de volta PIPEACONF/DSPACNTR/DSPASURF/DSPASTRIDE e a porta do conector
    // ativo, e confere enable + valores (F-02). DSPACNTR e comparado com o
    // valor COMPLETO programado (enable + formato 0x6<<26): se o hardware
    // recusar/coagir os bits de formato, a verificacao reprova. A porta e
    // lida de volta: se a escrita de enable for ignorada (eDP sem link, DDI
    // desligado), a verificacao reprova em vez de deixar o driver "OK".
    bool verify_mode() const {
        if (!ready_) return false;
        const uint32_t pipe = mmio_.rd32(mmio_.ctx, REG_PIPEACONF);
        const uint32_t cntr = mmio_.rd32(mmio_.ctx, REG_DSPACNTR);
        const uint32_t surf = mmio_.rd32(mmio_.ctx, REG_DSPASURF);
        const uint32_t stride = mmio_.rd32(mmio_.ctx, REG_DSPASTRIDE);
        const uint32_t port = mmio_.rd32(mmio_.ctx, mode_.connector == OutputConnector::EDP_INTERNAL
                                                          ? REG_PORT_EDP_A : REG_PORT_HDMI_B);
        if (pipe == 0xFFFFFFFFu || cntr == 0xFFFFFFFFu || surf == 0xFFFFFFFFu ||
            stride == 0xFFFFFFFFu || port == 0xFFFFFFFFu) return false;
        if ((pipe & 0x80000000u) == 0u) return false;
        if (cntr != DSPACNTR_MODE) return false;
        if (surf != fb_phys_) return false;
        if (stride != mode_.stride_bytes) return false;
        if ((port & 0x80000000u) == 0u) return false;
        return true;
    }

    // Envia os pixels do cursor para o hardware. Copia os 64x64 ARGB de `src64`
    // para o buffer fisico alinhado `phys_buf` (alocado pelo chamador — no boot,
    // 16 KiB do heap, que no GiraOS e identidade fisica) e guarda uma copia em
    // cursor_.pixels. Sem esta chamada, set_hw_cursor() apontaria para um buffer
    // com lixo: antes desta frente NENHUM codigo preenchia os pixels do cursor.
    // `phys_buf` e um ponteiro para memoria identidade (virtual == fisico).
    bool upload_hw_cursor(const uint32_t* src64, uint32_t* phys_buf) {
        if (!ready_ || !src64 || !phys_buf) return false;
        for (uint32_t i = 0; i < 64u * 64u; ++i) {
            cursor_.pixels[i] = src64[i];
            phys_buf[i] = src64[i];
        }
        cursor_uploaded_ = true;
        return true;
    }

    // Configura cursor de hardware 64x64 ARGB sem redesenhar o framebuffer.
    // O chamador deve ter enviado os pixels com upload_hw_cursor() antes de
    // habilitar: habilitar com buffer vazio mostra lixo no lugar do cursor.
    // Le CURCNTR_A de volta (G-07): se a escrita for ignorada (MMIO morto),
    // devolve false em vez de afirmar que o cursor mudou de estado — o
    // chamador (hide_cursor) nao marca o cursor como escondido sem prova.
    bool set_hw_cursor(uint32_t cursor_phys, bool enable) {
        if (!ready_) return false;
        cursor_.phys_addr = cursor_phys;
        cursor_.enabled = enable;
        const uint32_t cntr = enable ? (0x27u /* 64x64 ARGB32 */ | (1u << 28)) : 0u;
        mmio_.wr32(mmio_.ctx, REG_CURCNTR_A, cntr);
        if (enable) mmio_.wr32(mmio_.ctx, REG_CURBASE_A, cursor_phys);
        const uint32_t back = mmio_.rd32(mmio_.ctx, REG_CURCNTR_A);
        if (back == 0xFFFFFFFFu || back != cntr) {
            cursor_.enabled = false;
            return false;
        }
        return true;
    }

    // Posicao do cursor de hardware (convencao Intel: bit 0x8000 = negativo).
    // As coordenadas sao CLAMPADAS a +/-32767 antes de codificar (G-03):
    // |x| > 32767 corromperia a magnitude (ex.: -40000 virava 7232) e -INT32_MIN
    // e comportamento indefinido. O mouse real nunca produz esses valores
    // (tela <= 3840), mas a API nao aceita coordenada hostil.
    void move_hw_cursor(int32_t x, int32_t y) {
        if (!ready_) return;
        const int32_t cx = x < -32767 ? -32767 : (x > 32767 ? 32767 : x);
        const int32_t cy = y < -32767 ? -32767 : (y > 32767 ? 32767 : y);
        cursor_.x = cx;
        cursor_.y = cy;
        const uint32_t px = cx < 0 ? (0x8000u | static_cast<uint32_t>(-cx)) : static_cast<uint32_t>(cx & 0x7FFF);
        const uint32_t py = cy < 0 ? (0x8000u | static_cast<uint32_t>(-cy)) : static_cast<uint32_t>(cy & 0x7FFF);
        mmio_.wr32(mmio_.ctx, REG_CURPOS_A, (py << 16) | px);
    }

    // "Aceleracao 2D BLT": preenchimento solido (protegido contra integer overflow 32-bit).
    // HONESTO: isto e um loop da CPU sobre o framebuffer linear — NAO programa o
    // motor BLT da GPU. O contador blt_ops_ conta chamadas desta funcao e de blt_copy.
    void blt_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t xrgb) {
        if (!ready_ || !fb_ || w == 0 || h == 0 || x >= mode_.width || y >= mode_.height) return;
        const uint32_t max_w = mode_.width - x;
        const uint32_t max_h = mode_.height - y;
        if (w > max_w) w = max_w;
        if (h > max_h) h = max_h;
        if (!clip_rows_to_fb(y, h)) return;
        const uint32_t stride_px = mode_.stride_bytes / 4u;
        for (uint32_t row = 0; row < h; ++row) {
            uint32_t* dst = fb_ + (y + row) * stride_px + x;
            for (uint32_t col = 0; col < w; ++col) dst[col] = xrgb;
        }
        ++blt_ops_;
    }

    // "Aceleracao 2D BLT": copia de retangulo (freestanding, seguro para overflow 32-bit e sobreposicao).
    // HONESTO: copia da CPU dentro do framebuffer (origem E destino sao o fb_). NAO
    // copia de RAM para o framebuffer — para isso existe blt_upload(). NAO programa
    // o motor BLT da GPU.
    // P2-5: blt_copy NAO tem chamador em producao — o present() do compositor usa
    // blt_upload (RAM->fb), nao blt_copy (fb->fb). A funcao fica reservada a
    // operacoes fb->fb (o plano original previa blt_copy no present; a troca por
    // blt_upload foi tecnica: o backbuffer esta em RAM, nao no framebuffer).
    void blt_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t w, uint32_t h) {
        if (!ready_ || !fb_ || w == 0 || h == 0) return;
        if (sx >= mode_.width || sy >= mode_.height || dx >= mode_.width || dy >= mode_.height) return;
        const uint32_t max_sw = mode_.width - sx;
        const uint32_t max_dw = mode_.width - dx;
        const uint32_t max_sh = mode_.height - sy;
        const uint32_t max_dh = mode_.height - dy;
        if (w > max_sw) w = max_sw;
        if (w > max_dw) w = max_dw;
        if (h > max_sh) h = max_sh;
        if (h > max_dh) h = max_dh;
        // A origem e o destino tem que caber no buffer real (o maior dos dois manda).
        if (!clip_rows_to_fb(sy, h)) return;
        uint32_t dh = h;
        if (!clip_rows_to_fb(dy, dh)) return;
        h = dh < h ? dh : h;
        if (h == 0) return;
        const uint32_t stride_px = mode_.stride_bytes / 4u;
        if (dy <= sy) {
            for (uint32_t r = 0; r < h; ++r) {
                copy_pixels_overlap_safe(fb_ + (dy + r) * stride_px + dx,
                                         fb_ + (sy + r) * stride_px + sx, w);
            }
        } else {
            for (uint32_t r = h; r > 0; --r) {
                copy_pixels_overlap_safe(fb_ + (dy + r - 1u) * stride_px + dx,
                                         fb_ + (sy + r - 1u) * stride_px + sx, w);
            }
        }
        ++blt_ops_;
    }

    // Copia um retangulo de um buffer em RAM (`src`, stride `src_stride_px`) para
    // o framebuffer do driver — e o que o present() do compositor usa para levar o
    // backbuffer a tela quando o driver esta ligado. HONESTO: isto tambem e CPU
    // (mesmo custo que pix::vram_copy); existe para que o caminho de apresentacao
    // passe pelo driver (e seja contado em upload_ops_, separado de blt_ops_).
    // Nao confunde com o motor BLT: nao toca em nenhum registrador da GPU.
    // `src_stride_px` e VALIDADO (G-02): tem que ser >= w — um stride menor ou
    // zero leria fora do buffer de origem (o unico chamador de producao,
    // present_raw, passa w, que e o correto).
    void blt_upload(const uint32_t* src, uint32_t src_stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
        if (!ready_ || !fb_ || !src || w == 0 || h == 0 || x >= mode_.width || y >= mode_.height) return;
        if (src_stride_px < w) return;
        if (w > mode_.width - x) w = mode_.width - x;
        if (h > mode_.height - y) h = mode_.height - y;
        if (!clip_rows_to_fb(y, h)) return;
        const uint32_t stride_px = mode_.stride_bytes / 4u;
        for (uint32_t row = 0; row < h; ++row) {
            uint32_t* dst = fb_ + (y + row) * stride_px + x;
            const uint32_t* s = src + static_cast<size_t>(row) * src_stride_px;
            for (uint32_t col = 0; col < w; ++col) dst[col] = s[col];
        }
        ++upload_ops_;
    }

    bool ready() const { return ready_; }
    bool mode_verified() const { return mode_verified_; }
    bool cursor_uploaded() const { return cursor_uploaded_; }
    uint16_t device_id() const { return device_id_; }
    const DisplayMode& mode() const { return mode_; }
    const HwCursor& cursor() const { return cursor_; }
    const uint32_t* cursor_pixels() const { return cursor_.pixels; }
    uint32_t fb_phys() const { return fb_phys_; }
    uint64_t fb_bytes() const { return fb_bytes_; }
    bool edp_active() const { return edp_active_; }
    bool hdmi_active() const { return hdmi_active_; }
    uint64_t blt_ops() const { return blt_ops_; }
    uint64_t upload_ops() const { return upload_ops_; }

private:
    // Reseta TODO o estado do driver (G-06): usado por init() (antes de
    // validar) e por shutdown(). Um segundo init() sem set_mode() nao reusa
    // modo, cursor, flags ou estado salvo do ciclo anterior.
    void reset_state() {
        ready_ = false;
        mode_verified_ = false;
        cursor_uploaded_ = false;
        device_id_ = 0;
        mmio_ = MmioOps{};
        fb_ = nullptr;
        fb_phys_ = 0;
        fb_bytes_ = 0;
        mode_ = DisplayMode{};
        cursor_ = HwCursor{};
        edp_active_ = false;
        hdmi_active_ = false;
        saved_ = DisplayState{};
        blt_ops_ = 0;
        upload_ops_ = 0;
    }

    // Reduz `h` (linhas a partir de `y`) para caber no buffer real, quando o
    // tamanho e conhecido (fb_bytes_ != 0). Devolve false quando nenhuma linha
    // cabe. Sem fb_bytes conhecido, nao faz nada e devolve true.
    bool clip_rows_to_fb(uint32_t y, uint32_t& h) {
        if (fb_bytes_ == 0u || h == 0u) return h != 0u;
        const uint64_t fb_px = fb_bytes_ / 4u;
        const uint64_t stride_px = mode_.stride_bytes / 4u;
        if (stride_px == 0u) return false;
        const uint64_t first = static_cast<uint64_t>(y) * stride_px;
        if (first >= fb_px) { h = 0; return false; }
        const uint64_t rows = (fb_px - first) / stride_px;
        if (rows == 0u) { h = 0; return false; }
        if (static_cast<uint64_t>(h) > rows) h = static_cast<uint32_t>(rows);
        return h != 0u;
    }

    static void copy_pixels_overlap_safe(uint32_t* dst, const uint32_t* src, uint32_t count) {
        if (dst == src || count == 0u) return;
        const uintptr_t d_addr = reinterpret_cast<uintptr_t>(dst);
        const uintptr_t s_addr = reinterpret_cast<uintptr_t>(src);
        if (d_addr < s_addr) {
            for (uint32_t i = 0; i < count; ++i) dst[i] = src[i];
        } else {
            for (uint32_t i = count; i > 0u; --i) dst[i - 1u] = src[i - 1u];
        }
    }

    bool ready_ = false;
    bool mode_verified_ = false;   // ultimo set_mode passou na leitura de verificacao
    bool cursor_uploaded_ = false; // pixels 64x64 enviados por upload_hw_cursor()
    uint16_t device_id_ = 0;
    MmioOps mmio_{};
    uint32_t* fb_ = nullptr;
    uint32_t fb_phys_ = 0;
    uint64_t fb_bytes_ = 0;        // 0 = tamanho desconhecido (so o modo limita)
    DisplayMode mode_{};
    HwCursor cursor_{};
    bool edp_active_ = false;
    bool hdmi_active_ = false;
    DisplayState saved_{};   // estado do display antes do ultimo modeset (F-01)
    uint64_t blt_ops_ = 0;   // chamadas blt_fill/blt_copy (CPU — ver cabecalho)
    uint64_t upload_ops_ = 0; // chamadas blt_upload (CPU RAM -> framebuffer)
};

inline BroadwellGpu& hd5500() {
    static BroadwellGpu g;
    return g;
}

} // namespace intel_gpu
