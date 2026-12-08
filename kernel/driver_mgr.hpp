#pragma once
// GiraOS Elite v1.4 — Gerenciador Automatico de Drivers e Otimizacao por Dispositivo.
//
// Fluxo real de ponta a ponta (sem simulacoes nem botoes decorativos):
//   1. Varre o hardware real detectado (hw::inventory(): PCI, ACPI, SMBIOS, SoC, CPU, tela);
//   2. Aplica otimizacoes locais imediatas adequadas a arquitetura, CPU/SoC, RAM,
//      framebuffer (linear vs GOP.Blt) e categoria de dispositivo (Desktop,
//      Notebook, Tablet, Celular, TV, Hibrido);
//   3. Quando ha rede ativa e repositorio configurado, baixa o catalogo
//      (<repo>/manifest.gdrv) via HTTP/HTTPS (TLS 1.3), casa apenas pacotes
//      compativeis com os IDs de hardware realmente presentes, baixa cada pacote
//      .gdrv (ate 48 MiB), valida o SHA-256 criptografico, aplica as diretivas
//      de otimizacao e instala em /disco/drivers/<id>.gdrv (persistido no
//      volume de boot no modo firmware);
//   4. No boot, carrega automaticamente pacotes .gdrv ja instalados em /disco/drivers/.
#include "../arch/hw_detect.hpp"
#include "../net/http.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/vfs.hpp"
#include "../kernel/system.hpp"
#include "../ui/device_class.hpp"

namespace drvmgr {

static constexpr size_t MAX_PKGS = 24;
static constexpr size_t MAX_PKG_BYTES = 48u << 20; // limite de arquivo de 48 MiB

enum class PkgState : uint8_t {
    AVAILABLE = 0,   // encontrado no catalogo, compativel com este hardware
    DOWNLOADING,     // transferencia HTTP/HTTPS em andamento
    INSTALLED,       // verificado por SHA-256, salvo em /disco/drivers e aplicado
    FAILED,          // erro de rede ou SHA-256 invalido
    INCOMPATIBLE     // pacote do catalogo nao casa com o hardware desta maquina
};

struct Package {
    char     id[32] = "";
    char     hw_id[28] = "";
    char     arch[16] = "";       // "x86_64", "arm64", "armv7", "riscv64", "any"
    char     name[56] = "";
    char     version[16] = "";
    char     url[256] = "";
    char     sha256[65] = "";
    char     opts[128] = "";      // ex.: "prefetch=384;rep_min=64;transp=1"
    PkgState state = PkgState::AVAILABLE;
    bool     persistent = false;
    uint32_t bytes = 0;
    char     err[80] = "";
};

struct OptSummary {
    bool     applied = false;
    uint32_t prefetch = 256;
    uint32_t rep_min = 512;
    uint8_t  rec_scale = 0;       // 0 = auto, 1..4
    bool     rec_transp = true;
    bool     rec_anim = true;
    uint8_t  rec_touch = 0;       // 0 auto, 1 sempre, 2 nunca
    char     profile_name[64] = "Padrão balanceado";
    char     details[160] = "";
};

enum class Phase : uint8_t { IDLE = 0, FETCH_MANIFEST, FETCH_PKG, DONE, ERROR };

class Manager {
public:
    static constexpr const char* DRIVERS_DIR = "/disco/drivers";

    void init(const BootInfo& bi, OmniFS& fs, Settings& settings) {
        bi_ = &bi;
        fs_ = &fs;
        settings_ = &settings;
        bool fw = bi.boot_mode == BootMode::FIRMWARE && bi.efi_system_table != 0;
        hw::inventory().scan(bi, fw);
        load_installed_from_fs();
        apply_local_optimizations(false);
        kstd::strcpy_safe(status_, "Hardware detectado e perfil otimizado localmente.", sizeof(status_));
    }

    const char* repo_url() const { return repo_url_; }
    void set_repo_url(const char* url) {
        if (!url || !*url) return;
        kstd::strcpy_safe(repo_url_, url, sizeof(repo_url_));
    }

    Phase phase() const { return phase_; }
    bool busy() const { return phase_ == Phase::FETCH_MANIFEST || phase_ == Phase::FETCH_PKG; }
    const char* status() const { return status_; }
    const OptSummary& optimization() const { return opt_; }
    size_t pkg_count() const { return npkgs_; }
    const Package& pkg(size_t i) const { return pkgs_[i]; }
    int installed_count() const {
        int n = 0;
        for (size_t i = 0; i < npkgs_; ++i) if (pkgs_[i].state == PkgState::INSTALLED) ++n;
        return n;
    }
    int matched_count() const {
        int n = 0;
        for (size_t i = 0; i < npkgs_; ++i) if (pkgs_[i].state != PkgState::INCOMPATIBLE) ++n;
        return n;
    }

    // Revarre o hardware e aplica otimizacoes especificas para o dispositivo atual.
    // apply_ui = true tambem aplica recomendacoes de transparencia/escala/toque em Settings.
    void apply_local_optimizations(bool apply_ui = true) {
        if (!bi_) return;
        const BootInfo& bi = *bi_;
        bool fw = bi.boot_mode == BootMode::FIRMWARE && bi.efi_system_table != 0;
        hw::inventory().scan(bi, fw);
        const hw::Inventory& inv = hw::inventory();
        const soc::Info& si = inv.soc_info();
        soc::Tune& tn = soc::tune();

        OptSummary o{};
        o.applied = true;
        o.prefetch = tn.prefetch;
        o.rep_min = tn.rep_min;
        o.rec_transp = true;
        o.rec_anim = true;
        o.rec_scale = 0;
        o.rec_touch = 0;

        // 1. Perfil por memoria e tipo de video (GOP.Blt ou pouca RAM)
        bool low_ram = bi.total_ram_bytes > 0 && bi.total_ram_bytes <= (600ULL << 20);
        bool blt_only = (bi.fb.base_addr == 0 && bi.fb.blt_gop != 0);
        if (low_ram || blt_only) {
            o.rec_transp = !blt_only;
            o.rec_anim = !low_ram;
        }

        // 2. Perfil por categoria de dispositivo (Desktop / Notebook / Tablet / Celular / TV / Hibrido / VM)
        switch (inv.form_factor()) {
            case hw::FormFactor::PHONE:
                kstd::strcpy_safe(o.profile_name, "Celular (toque compacto + economia)", sizeof(o.profile_name));
                o.rec_touch = 1;
                o.prefetch = 128;
                break;
            case hw::FormFactor::TABLET:
                kstd::strcpy_safe(o.profile_name, "Tablet (alvos táteis + fluidez)", sizeof(o.profile_name));
                o.rec_touch = 1;
                o.prefetch = 192;
                break;
            case hw::FormFactor::TV:
                kstd::strcpy_safe(o.profile_name, "Televisão (10-foot UI 150%+)", sizeof(o.profile_name));
                o.rec_scale = 3; // 150%
                o.rec_touch = 2;
                break;
            case hw::FormFactor::NOTEBOOK:
                kstd::strcpy_safe(o.profile_name, "Notebook (produtividade + bateria)", sizeof(o.profile_name));
                o.prefetch = 256;
                break;
            case hw::FormFactor::HYBRID:
                kstd::strcpy_safe(o.profile_name, "Híbrido (alternância automática toque/desktop)", sizeof(o.profile_name));
                o.rec_touch = 0;
                break;
            case hw::FormFactor::VM:
                kstd::strcpy_safe(o.profile_name, "Máquina Virtual (VirtIO / SIMD otimizado)", sizeof(o.profile_name));
                o.prefetch = 384;
                break;
            default:
                kstd::strcpy_safe(o.profile_name, "Desktop (alto desempenho + SMP)", sizeof(o.profile_name));
                o.prefetch = 384;
                break;
        }

        // 3. Refinamento por SoC / Arquitetura
        if (si.vendor == soc::Vendor::BROADCOM) {
            kstd::strcpy_safe(o.profile_name, "Raspberry Pi (ARM64 + economia de banda)", sizeof(o.profile_name));
            o.prefetch = 192;
        } else if (si.vendor == soc::Vendor::QUALCOMM || si.vendor == soc::Vendor::APPLE) {
            o.prefetch = 384;
        } else if (si.core == soc::CoreClass::LITTLE) {
            o.prefetch = 128;
        }

        // [cache-l1l2l3, GAP-03] A sugestao por formato de dispositivo e um
        // TETO em relacao a base derivada da cache, nunca uma constante por
        // cima dela: com base de cache, o prefetch fica em
        // [base/2, base] (ex.: notebook 256 sobre base 256 = 256; VM 384
        // sobre base 256 = 256; celular 128 sobre base 256 = 128). Sem
        // base de cache, a sugestao vale como antes. rep_min nao e tocado
        // aqui (o.rep_min ja e o corrente). A otimizacao explicita por
        // pacote .gdrv (apply_directives) continua podendo pedir valores,
        // mas e TRAVADA a uma banda em torno da base (ver apply_directives):
        // um pacote nao pode mais escrever prefetch/rep_min arbitrarios
        // que destruam o tune derivado (H-10).
        if (tn.cache_tuned && tn.cache_prefetch > 0) {
            const uint32_t lo = tn.cache_prefetch / 2;
            const uint32_t hi = tn.cache_prefetch;
            if (o.prefetch < lo) o.prefetch = lo;
            if (o.prefetch > hi) o.prefetch = hi;
        }
        tn.prefetch = o.prefetch;
        tn.rep_min = o.rep_min;

        if (apply_ui && settings_) {
            if (blt_only) settings_->transparency = false;
            if (o.rec_scale) settings_->ui_scale = o.rec_scale;
            if (o.rec_touch) settings_->touch_mode = o.rec_touch;
        }

        o.details[0] = 0;
        kstd::strcat_safe(o.details, "pré-busca ", sizeof(o.details));
        kstd::cat_u64(o.details, o.prefetch, sizeof(o.details));
        kstd::strcat_safe(o.details, " B · ", sizeof(o.details));
        kstd::cat_u64(o.details, inv.active_drivers(), sizeof(o.details));
        kstd::strcat_safe(o.details, "/", sizeof(o.details));
        kstd::cat_u64(o.details, inv.count(), sizeof(o.details));
        kstd::strcat_safe(o.details, " dispositivos ativos", sizeof(o.details));
        if (blt_only) kstd::strcat_safe(o.details, " · modo Blt leve", sizeof(o.details));
        opt_ = o;
    }

    // Verifica politica de transporte do catalogo/pacotes (CWE-345):
    // HTTPS autenticado e obrigatorio para repositorios remotos; HTTP e aceito apenas
    // em hosts locais de loopback/QEMU-SLIRP (127.0.0.1, localhost, 10.0.2.2, [::1]) ou
    // quando explicitamente destravado por allow_insecure_http(true).
    bool is_trusted_url(const char* url) const {
        if (!url || !*url) return false;
        if (kstd::starts_with(url, "https://")) return true;
        if (!kstd::starts_with(url, "http://")) return false;
        if (allow_insecure_http_) return true;
        const char* host = url + 7;
        auto match_local = [&](const char* prefix) {
            size_t pl = kstd::strlen(prefix);
            if (memcmp(host, prefix, pl) != 0) return false;
            char c = host[pl];
            return c == 0 || c == ':' || c == '/';
        };
        return match_local("127.0.0.1") || match_local("localhost") ||
               match_local("10.0.2.2") || match_local("[::1]");
    }
    void allow_insecure_http(bool on) { allow_insecure_http_ = on; }

    // Inicia deteccao + busca online do catalogo de drivers e instalacao automatica.
    // auto_install = true baixa e instala automaticamente todos os pacotes compativeis.
    bool start_sync(bool auto_install = true) {
        if (busy()) return false;
        apply_local_optimizations(true);
        auto_install_ = auto_install;
        if (!net::stack().up()) {
            phase_ = Phase::DONE;
            kstd::strcpy_safe(status_, "Otimização local aplicada (sem rede para baixar catálogo online).", sizeof(status_));
            return false;
        }
        char url[320];
        kstd::strcpy_safe(url, repo_url_, sizeof(url));
        size_t len = kstd::strlen(url);
        if (len && url[len - 1] != '/') kstd::strcat_safe(url, "/", sizeof(url));
        kstd::strcat_safe(url, "manifest.gdrv", sizeof(url));

        if (!is_trusted_url(url)) {
            phase_ = Phase::ERROR;
            kstd::strcpy_safe(status_, "Catálogo rejeitado: exija HTTPS autenticado para repositórios remotos.", sizeof(status_));
            return false;
        }

        client_.start(net::stack(), url);
        phase_ = Phase::FETCH_MANIFEST;
        dl_idx_ = -1;
        kstd::strcpy_safe(status_, "Baixando catálogo de drivers…", sizeof(status_));
        return true;
    }

    // Baixa e instala um pacote especifico do catalogo (indice i).
    bool install_package(size_t i) {
        if (i >= npkgs_ || busy()) return false;
        if (!net::stack().up()) {
            kstd::strcpy_safe(status_, "Sem conexão de rede para baixar o driver.", sizeof(status_));
            return false;
        }
        if (!pkgs_[i].url[0]) return false;
        if (!is_trusted_url(pkgs_[i].url)) {
            pkgs_[i].state = PkgState::FAILED;
            kstd::strcpy_safe(pkgs_[i].err, "URL HTTP remota bloqueada (use HTTPS)", sizeof(pkgs_[i].err));
            kstd::strcpy_safe(status_, "Download bloqueado: pacote exige HTTPS.", sizeof(status_));
            return false;
        }
        dl_idx_ = static_cast<int>(i);
        pkgs_[i].state = PkgState::DOWNLOADING;
        pkgs_[i].err[0] = 0;
        client_.start(net::stack(), pkgs_[i].url);
        phase_ = Phase::FETCH_PKG;
        kstd::strcpy_safe(status_, "Baixando ", sizeof(status_));
        kstd::strcat_safe(status_, pkgs_[i].name, sizeof(status_));
        kstd::strcat_safe(status_, "…", sizeof(status_));
        return true;
    }

    // Carrega um catalogo ja em memoria (util para testes e pacotes offline).
    size_t parse_manifest(const char* text, size_t len) {
        Package prev[MAX_PKGS]{};
        size_t prev_n = npkgs_;
        for (size_t i = 0; i < prev_n; ++i) prev[i] = pkgs_[i];
        npkgs_ = 0;
        const char* cur_arch = current_arch_tag();
        const hw::Inventory& inv = hw::inventory();
        size_t p = 0;
        while (p < len && npkgs_ < MAX_PKGS) {
            size_t e = p;
            while (e < len && text[e] != '\n' && text[e] != '\r') ++e;
            size_t llen = e - p;
            if (llen > 4 && memcmp(text + p, "pkg|", 4) == 0) {
                char line[512];
                size_t cp = llen < sizeof(line) - 1 ? llen : sizeof(line) - 1;
                memcpy(line, text + p, cp);
                line[cp] = 0;
                Package pkg{};
                if (parse_pkg_line(line + 4, pkg)) {
                    bool arch_ok = kstd::streq(pkg.arch, "any") || kstd::streq(pkg.arch, cur_arch);
                    bool hw_ok = inv.matches_hw_id(pkg.hw_id);
                    if (is_installed_on_fs(pkg.id, pkg.sha256)) {
                        pkg.state = PkgState::INSTALLED;
                        pkg.persistent = true;
                        for (size_t k = 0; k < prev_n; ++k) {
                            if (prev[k].state == PkgState::INSTALLED &&
                                kstd::streq(prev[k].id, pkg.id) &&
                                streq_ci(prev[k].sha256, pkg.sha256)) {
                                pkg.persistent = prev[k].persistent;
                                kstd::strcpy_safe(pkg.err, prev[k].err, sizeof(pkg.err));
                                break;
                            }
                        }
                    } else {
                        pkg.state = (arch_ok && hw_ok) ? PkgState::AVAILABLE : PkgState::INCOMPATIBLE;
                    }
                    pkgs_[npkgs_++] = pkg;
                }
            }
            p = e;
            while (p < len && (text[p] == '\n' || text[p] == '\r')) ++p;
        }
        return npkgs_;
    }

    // Progresso nao bloqueante (chamado a cada quadro). Retorna true se o estado mudou.
    bool poll() {
        if (!busy()) return false;
        client_.poll(net::stack());
        if (client_.busy()) return false;

        if (phase_ == Phase::FETCH_MANIFEST) {
            if (client_.state() != net::http::Client::State::DONE || client_.status() < 200 || client_.status() >= 300) {
                phase_ = Phase::ERROR;
                kstd::strcpy_safe(status_, "Catálogo indisponível: ", sizeof(status_));
                kstd::strcat_safe(status_, client_.error()[0] ? client_.error() : "erro HTTP", sizeof(status_));
                return true;
            }
            const kbuf& body = client_.body();
            parse_manifest(body.data ? body.data : "", body.size);
            if (auto_install_ && start_next_download()) return true;
            phase_ = Phase::DONE;
            finish_status();
            return true;
        }

        if (phase_ == Phase::FETCH_PKG && dl_idx_ >= 0 && static_cast<size_t>(dl_idx_) < npkgs_) {
            Package& pk = pkgs_[static_cast<size_t>(dl_idx_)];
            if (client_.state() != net::http::Client::State::DONE || client_.status() < 200 || client_.status() >= 300) {
                pk.state = PkgState::FAILED;
                kstd::strcpy_safe(pk.err, client_.error()[0] ? client_.error() : "falha HTTP", sizeof(pk.err));
            } else {
                const kbuf& body = client_.body();
                install_verified_bytes(pk, reinterpret_cast<const uint8_t*>(body.data), body.size);
            }
            dl_idx_ = -1;
            if (auto_install_ && start_next_download()) return true;
            phase_ = Phase::DONE;
            finish_status();
            return true;
        }
        return false;
    }

    // Verifica SHA-256 obrigatorio, valida ID seguro (sem traversal), grava em /disco/drivers/<id>.gdrv e aplica otimizacoes.
    bool install_verified_bytes(Package& pk, const uint8_t* data, size_t len) {
        if (!data || len == 0 || len > MAX_PKG_BYTES) {
            pk.state = PkgState::FAILED;
            kstd::strcpy_safe(pk.err, "pacote vazio ou acima de 48 MiB", sizeof(pk.err));
            return false;
        }
        if (!is_safe_id(pk.id)) {
            pk.state = PkgState::FAILED;
            kstd::strcpy_safe(pk.err, "identificador de pacote inválido", sizeof(pk.err));
            return false;
        }
        if (kstd::strlen(pk.sha256) != 64) {
            pk.state = PkgState::FAILED;
            kstd::strcpy_safe(pk.err, "SHA-256 ausente ou incompleto (pacote rejeitado)", sizeof(pk.err));
            return false;
        }
        {
            uint8_t dig[32];
            crypto::Sha256::hash(data, len, dig);
            char hex[65];
            format_hex(dig, 32, hex);
            if (!streq_ci(hex, pk.sha256)) {
                pk.state = PkgState::FAILED;
                kstd::strcpy_safe(pk.err, "SHA-256 inválido (pacote rejeitado)", sizeof(pk.err));
                return false;
            }
        }
        // Salva no OmniFS (/disco/drivers/<id>.gdrv) e tenta persistir no volume de boot
        bool persisted = false;
        bool boot_write_failed = false;
        if (fs_) {
            int dir = fs_->mkdirs(OmniFS::ROOT, DRIVERS_DIR);
            if (dir < 0) {
                pk.state = PkgState::FAILED;
                kstd::strcpy_safe(pk.err, "falha ao criar /disco/drivers no OmniFS", sizeof(pk.err));
                return false;
            }
            char fname[48];
            kstd::strcpy_safe(fname, pk.id, sizeof(fname));
            kstd::strcat_safe(fname, ".gdrv", sizeof(fname));
            int nd = fs_->find_child(dir, fname);
            bool fs_ok = false;
            if (nd < 0) {
                nd = fs_->create_bin(dir, fname, false, data, len);
                fs_ok = (nd >= 0);
            } else {
                fs_ok = (fs_->write_bin(nd, data, len, false) == FsError::OK);
            }
            if (!fs_ok) {
                pk.state = PkgState::FAILED;
                kstd::strcpy_safe(pk.err, "falha ao gravar pacote no OmniFS", sizeof(pk.err));
                return false;
            }
            if (bi_ && hal::can_write_boot_volume()) {
                char rel[96];
                kstd::strcpy_safe(rel, bi_->disk_from_subdir ? "giraos_disk/drivers/" : "drivers/", sizeof(rel));
                kstd::strcat_safe(rel, fname, sizeof(rel));
                persisted = hal::write_boot_file(rel, data, len);
                boot_write_failed = !persisted;
            }
        }
        // Aplica diretivas do pacote e do manifesto somente apos gravacao bem-sucedida
        apply_directives(pk.opts);
        apply_directives_buf(reinterpret_cast<const char*>(data), len);
        hw::inventory().mark_package_installed(pk.hw_id, pk.name);
        pk.bytes = static_cast<uint32_t>(len);
        pk.persistent = persisted;
        pk.state = PkgState::INSTALLED;
        if (boot_write_failed) {
            kstd::strcpy_safe(pk.err, "em RAM (não persistido no volume de boot)", sizeof(pk.err));
        } else {
            pk.err[0] = 0;
        }
        return true;
    }

    void release() {
        client_.release();
        phase_ = Phase::IDLE;
    }

private:
    const char* current_arch_tag() const {
        if (!bi_) return "x86_64";
        switch (bi_->arch) {
            case CpuArch::ARM64:   return "arm64";
            case CpuArch::ARM32:   return "armv7";
            case CpuArch::RISCV64: return "riscv64";
            default:               return "x86_64";
        }
    }

    static bool is_safe_id(const char* s) {
        if (!s || !*s) return false;
        size_t n = 0;
        for (; s[n]; ++n) {
            char c = s[n];
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (!ok) return false;
        }
        return n > 0 && n <= 30;
    }

    static bool streq_ci(const char* a, const char* b) {
        while (*a && *b) {
            if (kstd::to_lower(*a) != kstd::to_lower(*b)) return false;
            ++a; ++b;
        }
        return *a == 0 && *b == 0;
    }

    static void format_hex(const uint8_t* d, size_t n, char* out) {
        static constexpr char H[] = "0123456789abcdef";
        for (size_t i = 0; i < n; ++i) { out[i * 2] = H[d[i] >> 4]; out[i * 2 + 1] = H[d[i] & 15]; }
        out[n * 2] = 0;
    }

    static bool parse_pkg_line(char* s, Package& pk) {
        char* f[8]{};
        int nf = 0;
        f[nf++] = s;
        for (char* p = s; *p && nf < 8; ++p) {
            if (*p == '|') { *p = 0; f[nf++] = p + 1; }
        }
        if (nf < 7) return false;
        kstd::strcpy_safe(pk.id, f[0], sizeof(pk.id));
        kstd::strcpy_safe(pk.hw_id, f[1], sizeof(pk.hw_id));
        kstd::strcpy_safe(pk.arch, f[2], sizeof(pk.arch));
        kstd::strcpy_safe(pk.name, f[3], sizeof(pk.name));
        kstd::strcpy_safe(pk.version, f[4], sizeof(pk.version));
        kstd::strcpy_safe(pk.url, f[5], sizeof(pk.url));
        kstd::strcpy_safe(pk.sha256, f[6], sizeof(pk.sha256));
        if (nf >= 8) kstd::strcpy_safe(pk.opts, f[7], sizeof(pk.opts));
        return is_safe_id(pk.id) && pk.name[0] != 0 && kstd::strlen(pk.sha256) == 64;
    }

    // Verifica se o arquivo local existe E se o SHA-256 real do conteudo confere com o catalogo.
    // Se o catalogo oferecer versao mais nova (SHA-256 diferente), retorna false para permitir atualizacao.
    bool is_installed_on_fs(const char* id, const char* expected_sha256) const {
        if (!fs_ || !id || !*id || !expected_sha256 || kstd::strlen(expected_sha256) != 64) return false;
        int dir = fs_->resolve(DRIVERS_DIR, OmniFS::ROOT);
        if (dir < 0) return false;
        char fn[48];
        kstd::strcpy_safe(fn, id, sizeof(fn));
        kstd::strcat_safe(fn, ".gdrv", sizeof(fn));
        int nd = fs_->find_child(dir, fn);
        if (nd < 0) return false;
        const OmniNode& node = fs_->node(nd);
        if (node.is_dir || !node.content || node.size_bytes == 0) return false;
        uint8_t dig[32];
        crypto::Sha256::hash(node.content, static_cast<size_t>(node.size_bytes), dig);
        char hex[65];
        format_hex(dig, 32, hex);
        return streq_ci(hex, expected_sha256);
    }

    void load_installed_from_fs() {
        if (!fs_) return;
        int dir = fs_->resolve(DRIVERS_DIR, OmniFS::ROOT);
        if (dir < 0) return;
        kvec<int> kids;
        fs_->children_of(dir, kids);
        for (size_t i = 0; i < kids.size; ++i) {
            const OmniNode& nd = fs_->node(kids[i]);
            if (nd.is_dir || !nd.size_bytes) continue;
            apply_directives_buf(nd.content, static_cast<size_t>(nd.size_bytes));
        }
        kids.release();
    }

    void apply_directives(const char* s) {
        if (!s || !*s) return;
        const char* p = s;
        while (*p) {
            while (*p == ';' || *p == ' ' || *p == '\n' || *p == '\r') ++p;
            if (!*p) break;
            char k[32], v[64];
            size_t ki = 0, vi = 0;
            while (*p && *p != '=' && *p != ';' && *p != '\n' && *p != '\r' && ki + 1 < sizeof(k)) k[ki++] = *p++;
            k[ki] = 0;
            if (*p == '=') {
                ++p;
                while (*p && *p != ';' && *p != '\n' && *p != '\r' && vi + 1 < sizeof(v)) v[vi++] = *p++;
            }
            v[vi] = 0;
            int64_t num = 0;
            bool is_num = kstd::parse_i64(v, num);
            // [H-10] Pacote .gdrv e ordem explicita, mas NAO pode escrever
            // prefetch/rep_min arbitrarios por cima da base derivada da
            // cache: com cache_tuned, o valor do pacote e TRAVADO a uma
            // banda em torno da base (prefetch [base/4, base*2],
            // rep_min [base/8, base*4], sempre dentro dos limites
            // absolutos antigos). A BASE (cache_prefetch/cache_rep_min)
            // nunca e tocada aqui: BALANCED continua podendo restaura-la.
            // Sem base de cache valem os limites absolutos de antes.
            if (kstd::streq(k, "prefetch") && is_num && num >= 64 && num <= 1024) {
                int64_t lo = 64, hi = 1024;
                if (soc::tune().cache_tuned && soc::tune().cache_prefetch > 0) {
                    const int64_t b = soc::tune().cache_prefetch;
                    if (b / 4 > lo) lo = b / 4;
                    if (b * 2 < hi) hi = b * 2;
                }
                if (num < lo) num = lo;
                if (num > hi) num = hi;
                soc::tune().prefetch = static_cast<uint32_t>(num);
                opt_.prefetch = static_cast<uint32_t>(num);
            } else if (kstd::streq(k, "rep_min") && is_num && num >= 32 && num <= 4096) {
                int64_t lo = 32, hi = 4096;
                if (soc::tune().cache_tuned && soc::tune().cache_rep_min > 0) {
                    const int64_t b = soc::tune().cache_rep_min;
                    if (b / 8 > lo) lo = b / 8;
                    if (b * 4 < hi) hi = b * 4;
                }
                if (num < lo) num = lo;
                if (num > hi) num = hi;
                soc::tune().rep_min = static_cast<uint32_t>(num);
                opt_.rep_min = static_cast<uint32_t>(num);
            } else if (kstd::streq(k, "transp") && is_num && settings_) {
                settings_->transparency = num != 0;
                opt_.rec_transp = num != 0;
            } else if (kstd::streq(k, "anim") && is_num && settings_) {
                settings_->animations = num != 0;
                opt_.rec_anim = num != 0;
            } else if (kstd::streq(k, "scale") && is_num && num >= 0 && num <= 4 && settings_) {
                settings_->ui_scale = static_cast<uint8_t>(num);
                opt_.rec_scale = static_cast<uint8_t>(num);
            } else if (kstd::streq(k, "profile") && v[0]) {
                kstd::strcpy_safe(opt_.profile_name, v, sizeof(opt_.profile_name));
            }
        }
    }

    void apply_directives_buf(const char* data, size_t len) {
        if (!data || len < 5) return;
        // Pacote .gdrv pode ter cabecalho texto "GDRV1\nchave=valor\n..."
        if (memcmp(data, "GDRV1", 5) != 0) return;
        size_t take = len < 2048 ? len : 2048;
        char buf[2049];
        memcpy(buf, data, take);
        buf[take] = 0;
        apply_directives(buf + 5);
    }

    bool start_next_download() {
        for (size_t i = 0; i < npkgs_; ++i) {
            if (pkgs_[i].state == PkgState::AVAILABLE && pkgs_[i].url[0]) {
                if (!is_trusted_url(pkgs_[i].url)) {
                    pkgs_[i].state = PkgState::FAILED;
                    kstd::strcpy_safe(pkgs_[i].err, "URL HTTP remota bloqueada (use HTTPS)", sizeof(pkgs_[i].err));
                    continue;
                }
                dl_idx_ = static_cast<int>(i);
                pkgs_[i].state = PkgState::DOWNLOADING;
                client_.start(net::stack(), pkgs_[i].url);
                phase_ = Phase::FETCH_PKG;
                kstd::strcpy_safe(status_, "Baixando ", sizeof(status_));
                kstd::strcat_safe(status_, pkgs_[i].name, sizeof(status_));
                kstd::strcat_safe(status_, "…", sizeof(status_));
                return true;
            }
        }
        return false;
    }

    void finish_status() {
        int inst = installed_count();
        int match = matched_count();
        status_[0] = 0;
        kstd::cat_u64(status_, static_cast<uint64_t>(inst), sizeof(status_));
        kstd::strcat_safe(status_, "/", sizeof(status_));
        kstd::cat_u64(status_, static_cast<uint64_t>(match), sizeof(status_));
        kstd::strcat_safe(status_, " pacotes compatíveis instalados · sistema otimizado.", sizeof(status_));
    }

    const BootInfo*  bi_ = nullptr;
    OmniFS*          fs_ = nullptr;
    Settings*        settings_ = nullptr;
    net::http::Client client_{};
    char             repo_url_[200] = "https://drivers.giraos.local/v1.6";
    Package          pkgs_[MAX_PKGS]{};
    size_t           npkgs_ = 0;
    int              dl_idx_ = -1;
    bool             auto_install_ = false;
    bool             allow_insecure_http_ = false;
    Phase            phase_ = Phase::IDLE;
    OptSummary       opt_{};
    char             status_[140] = "Aguardando detecção";
};

inline Manager& manager() {
    static constinit Manager m{};
    return m;
}

} // namespace drvmgr

