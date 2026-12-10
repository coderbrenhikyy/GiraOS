#pragma once
// GiraOS Setup — acoes de instalacao/remocao, copia de logs e criptografia da senha.
#include "sistema.hpp"
#include <bcrypt.h>

namespace gs {

// ---------------------------------------------------------------- SHA-256 / PBKDF2 (RFC 8018)
// [FASE2-R2 dedup Nota 7] Este `Sha256` e uma copia proposital, especifica
// do setup host (Windows/MSVC, std:: + BCrypt): o canonico do kernel
// (`kernel/crypto/sha2.hpp`, `crypto::Sha256`) e freestanding e depende de
// `arch/cpu.hpp` + intrinsecos GCC/Clang, e nao pode ser compartilhado com
// este build sem MSVC para verificar. NAO unificar sem esse build. Os
// valores sao os mesmos (FIPS 180-4; vetores conferidos em
// `tests/r2_crypto_vectors_test.cpp` no lado do kernel).
struct Sha256 {
    uint32_t h[8]; uint64_t len = 0; uint8_t buf[64]; size_t n = 0;
    static uint32_t ror(uint32_t x, int r) { return (x >> r) | (x << (32 - r)); }
    Sha256() { const uint32_t i[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}; memcpy(h, i, 32); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; ++i) { uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const void* d, size_t l) { const uint8_t* p = (const uint8_t*)d; len += l; while (l) { size_t k = 64 - n < l ? 64 - n : l; memcpy(buf + n, p, k); n += k; p += k; l -= k; if (n == 64) { block(buf); n = 0; } } }
    void final(uint8_t out[32]) {
        uint64_t bits = len * 8; uint8_t pad = 0x80; update(&pad, 1); uint8_t z = 0; while (n != 56) update(&z, 1);
        uint8_t L[8]; for (int i = 0; i < 8; ++i) L[i] = (uint8_t)(bits >> (56 - 8 * i)); update(L, 8);
        for (int i = 0; i < 8; ++i) { out[4 * i] = (uint8_t)(h[i] >> 24); out[4 * i + 1] = (uint8_t)(h[i] >> 16); out[4 * i + 2] = (uint8_t)(h[i] >> 8); out[4 * i + 3] = (uint8_t)h[i]; }
    }
    static void hash(const void* d, size_t l, uint8_t o[32]) { Sha256 s; s.update(d, l); s.final(o); }
};
inline void hmac(const uint8_t* k, size_t kl, const uint8_t* m, size_t ml, uint8_t out[32]) {
    uint8_t kb[64]{}; if (kl > 64) Sha256::hash(k, kl, kb); else memcpy(kb, k, kl);
    uint8_t ip[64], op[64]; for (int i = 0; i < 64; ++i) { ip[i] = kb[i] ^ 0x36; op[i] = kb[i] ^ 0x5c; }
    uint8_t in[32]; Sha256 a; a.update(ip, 64); a.update(m, ml); a.final(in);
    Sha256 b; b.update(op, 64); b.update(in, 32); b.final(out);
}
inline void pbkdf2(const std::string& pw, const uint8_t* salt, size_t sl, uint32_t iter, uint8_t* out, size_t ol) {
    for (uint32_t blk = 1; ol; ++blk) {
        std::vector<uint8_t> s(salt, salt + sl); s.push_back((uint8_t)(blk >> 24)); s.push_back((uint8_t)(blk >> 16)); s.push_back((uint8_t)(blk >> 8)); s.push_back((uint8_t)blk);
        uint8_t u[32], t[32]; hmac((const uint8_t*)pw.data(), pw.size(), s.data(), s.size(), u); memcpy(t, u, 32);
        for (uint32_t i = 1; i < iter; ++i) { hmac((const uint8_t*)pw.data(), pw.size(), u, 32, u); for (int k = 0; k < 32; ++k) t[k] ^= u[k]; }
        size_t k = ol < 32 ? ol : 32; memcpy(out, t, k); out += k; ol -= k;
    }
}
inline std::string hex(const uint8_t* d, size_t n) { static const char* H = "0123456789abcdef"; std::string s; for (size_t i = 0; i < n; ++i) { s += H[d[i] >> 4]; s += H[d[i] & 15]; } return s; }
// Mesmo formato do GiraOS (kernel/crypto/pbkdf2.hpp): pbkdf2-sha256$iter$sal$chave
inline std::string password_record(const std::wstring& pw, uint32_t iter = 310000) {
    if (pw.empty()) return "";
    if (iter < 310000) iter = 310000;
    uint8_t salt[16]{};
    // Fail-closed: nunca gera sal previsivel com GetTickCount()
    if (BCryptGenRandom(nullptr, salt, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return "";
    uint8_t dk[32]{};
    pbkdf2(utf8(pw), salt, 16, iter, dk, 32);
    std::string rec = "pbkdf2-sha256$" + std::to_string(iter) + "$" + hex(salt, 16) + "$" + hex(dk, 32);
    SecureZeroMemory(salt, sizeof(salt));
    SecureZeroMemory(dk, sizeof(dk));
    return rec;
}

// ---------------------------------------------------------------- opcoes
enum class Mode { DUAL = 0, REPLACE = 1, LIVE_USB = 2, REMOVE = 3 };
struct Options {
    Mode mode = Mode::DUAL;
    uint64_t data_mb = 32000;            // particao GiraOS Data (FAT32; diskpart formata ate 32 GB)
    std::wstring fullname, user = L"admin", host = L"giraos-pc", password;
    bool abnt2 = true; int tz_min = -180;
    bool disable_fast_startup = true, restore_point = true, logs_task = true, reboot_firmware_first = true;
    int menu_seconds = 5;
    wchar_t usb_letter = 0;              // letra do pendrive removivel (0 = primeiro removivel FAT32 encontrado)
};

struct Progress { virtual void step(int pct, const std::wstring& what) = 0; virtual ~Progress() = default; };

inline std::wstring exe_path() { wchar_t b[MAX_PATH]; GetModuleFileNameW(nullptr, b, MAX_PATH); return b; }
inline std::wstring exe_dir() { std::wstring p = exe_path(); return p.substr(0, p.find_last_of(L'\\')); }
inline std::wstring program_dir() {
    wchar_t b[MAX_PATH] = L"";
    if (GetEnvironmentVariableW(L"ProgramFiles", b, MAX_PATH) > 0 && b[0])
        return std::wstring(b) + L"\\GiraOS";
    wchar_t sd[MAX_PATH] = L"C:";
    GetEnvironmentVariableW(L"SystemDrive", sd, MAX_PATH);
    return std::wstring(sd) + L"\\Program Files\\GiraOS";
}
inline void harden_program_dir(const std::wstring& dir) {
    if (g_simulacao) return;
    // Restringe escrita a SYSTEM e Administradores (previne LPE via tarefa agendada /RL HIGHEST)
    run(sys_exe(L"icacls.exe") + L" \"" + dir + L"\" /inheritance:r /grant:r *S-1-5-18:(OI)(CI)F /grant:r *S-1-5-32-544:(OI)(CI)F /grant:r *S-1-5-32-545:(OI)(CI)RX", true, 30000);
}

// Carregador UEFI: carrega EXCLUSIVAMENTE o recurso embutido GIRAOS_EFI (bloqueia sideloading externo).
inline bool load_efi(std::vector<uint8_t>& out, std::wstring& from) {
    HRSRC r = FindResourceW(nullptr, L"GIRAOS_EFI", RT_RCDATA);
    if (!r) return false;
    HGLOBAL g = LoadResource(nullptr, r); DWORD n = SizeofResource(nullptr, r);
    const uint8_t* p = (const uint8_t*)LockResource(g);
    if (!p || n < 1024) return false;
    out.assign(p, p + n); from = L"recurso embutido GIRAOS_EFI no GiraOS-Setup.exe";
    return true;
}
// PE32+ x86-64 com subsistema EFI application (10)
inline bool efi_valid(const std::vector<uint8_t>& b) {
    if (b.size() < 512 || b[0] != 'M' || b[1] != 'Z') return false;
    uint32_t pe = *(const uint32_t*)&b[0x3C];
    if (pe + 0x60 > b.size() || memcmp(&b[pe], "PE\0\0", 4) != 0) return false;
    uint16_t mach = *(const uint16_t*)&b[pe + 4], magic = *(const uint16_t*)&b[pe + 24], subsys = *(const uint16_t*)&b[pe + 24 + 68];
    return mach == 0x8664 && magic == 0x20B && subsys == 10;
}

inline bool write_file(const std::wstring& path, const void* d, size_t n) {
    if (g_simulacao) { log().info(fmt(L"[SIMULACAO] gravaria %s (%zu bytes)", path.c_str(), n)); return true; }
    FILE* f = _wfopen(path.c_str(), L"wb"); if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n; ok = fclose(f) == 0 && ok; return ok;
}
inline bool read_all(const std::wstring& path, std::vector<uint8_t>& out) {
    FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0); bool ok = fread(out.data(), 1, out.size(), f) == out.size(); fclose(f); return ok;
}
inline bool mkdirs(const std::wstring& p) { if (g_simulacao) return true; int r = SHCreateDirectoryExW(nullptr, p.c_str(), nullptr); return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS; }

inline bool diskpart(const std::string& script, Run& r) {
    log().block(L"Roteiro do diskpart (pipe stdin seguro)", wide(script));
    if (g_simulacao) { r.started = true; r.code = 0; return true; }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_rd = nullptr, in_wr = nullptr, out_rd = nullptr, out_wr = nullptr;
    if (!CreatePipe(&in_rd, &in_wr, &sa, 0)) return false;
    SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
    if (!CreatePipe(&out_rd, &out_wr, &sa, 0)) { CloseHandle(in_rd); CloseHandle(in_wr); return false; }
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = in_rd;
    si.hStdOutput = out_wr;
    si.hStdError = out_wr;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = sys_exe(L"diskpart.exe");
    std::vector<wchar_t> cmdbuf(cmd.begin(), cmd.end()); cmdbuf.push_back(0);
    BOOL ok = CreateProcessW(nullptr, cmdbuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(in_rd);
    CloseHandle(out_wr);
    if (!ok) {
        CloseHandle(in_wr); CloseHandle(out_rd);
        return false;
    }
    DWORD written = 0;
    WriteFile(in_wr, script.data(), static_cast<DWORD>(script.size()), &written, nullptr);
    CloseHandle(in_wr); // sinaliza EOF ao diskpart

    std::string out_raw;
    char buf[1024]; DWORD got = 0;
    while (ReadFile(out_rd, buf, sizeof(buf), &got, nullptr) && got > 0) out_raw.append(buf, got);
    CloseHandle(out_rd);

    WaitForSingleObject(pi.hProcess, 600000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    r.started = true;
    r.code = code;
    r.out = wide(out_raw);
    return r.started && r.code == 0;
}

// Monta a ESP numa letra livre (mountvol X: /S) e devolve a letra.
inline bool g_esp_mounted_by_us = false;
inline wchar_t mount_esp() {
    g_esp_mounted_by_us = false;
    wchar_t L = free_letter(L'S');
    if (!L) return 0;
    Run r = run(sys_exe(L"mountvol.exe") + fmt(L" %c: /S", L), true, 30000);
    if (g_simulacao) { g_esp_mounted_by_us = true; return L; }
    if (r.code != 0) { // ja montada externamente: nao desmontar depois
        for (wchar_t c = L'C'; c <= L'Z'; ++c) if (GetFileAttributesW(fmt(L"%c:\\EFI\\Microsoft\\Boot\\bootmgfw.efi", c).c_str()) != INVALID_FILE_ATTRIBUTES && c != L'C') return c;
        return 0;
    }
    g_esp_mounted_by_us = true;
    return L;
}
inline void unmount_esp(wchar_t L) {
    if (L && g_esp_mounted_by_us) {
        run(sys_exe(L"mountvol.exe") + fmt(L" %c: /D", L), true, 30000);
        g_esp_mounted_by_us = false;
    }
}

inline std::wstring bcd_guid(const std::wstring& out) {
    size_t a = out.find(L'{'), b = out.find(L'}', a == std::wstring::npos ? 0 : a);
    if (a == std::wstring::npos || b == std::wstring::npos || b - a != 37) return L"";
    return out.substr(a, b - a + 1);
}
// Entradas de firmware com descricao "GiraOS" (para remover/reaproveitar).
inline std::vector<std::wstring> bcd_find_giraos() { return bcd_firmware_giraos(); }

inline std::string cfg_text(const Options& o, const std::wstring& data_guid, bool open_installer, bool live_usb = false) {
    std::string s = "# GiraOS Elite v4.8.3 — criado pelo GiraOS Setup para Windows\n";
    if (live_usb) {
        s += "modo=live\ninstalado=0\ndualboot=0\n";
    } else {
        s += "instalado=1\ndualboot=1\n";
    }
    s += "tempo=" + std::to_string(o.menu_seconds) + "\n";
    s += o.abnt2 ? "teclado=abnt2\n" : "teclado=us\n";
    if (!live_usb) s += "modo=auto\n";
    auto clean = [](const std::wstring& w) { std::string u = utf8(w); for (char& c : u) if (c == '\n' || c == '\r') c = ' '; return u; };
    s += "hostname=" + clean(o.host.empty() ? L"giraos-pc" : o.host) + "\n";
    s += "usuario=" + clean(o.user.empty() ? L"admin" : o.user) + "\n";
    if (!o.fullname.empty()) s += "nome=" + clean(o.fullname) + "\n";
    std::string rec = password_record(o.password);
    if (!rec.empty()) s += "senha=" + rec + "\n";
    s += "fuso=" + std::to_string(o.tz_min) + "\n";
    if (!data_guid.empty()) s += "dados=" + utf8(data_guid) + "\n";
    if (open_installer) s += "instalador=1\n";
    return s;
}

struct Outcome { bool ok = false; std::wstring summary, error, data_guid, bcd_id, bcd_backup; wchar_t data_letter = 0; };

// ---------------------------------------------------------------- protecoes Dell Inspiron 15 5558 (v4.1)
inline bool require_ac_charger(const Machine& m, std::wstring& err) {
    if (g_simulacao || m.fake) {
        log().info(L"verificacao AC: modo simulacao/teste (seguindo)");
        return true;
    }
    SYSTEM_POWER_STATUS ps{};
    if (!GetSystemPowerStatus(&ps) || ps.ACLineStatus != 1) {
        err = L"Carregador AC desconectado ou estado de energia desconhecido (fail-closed). Conecte o notebook na tomada antes de continuar (no Dell Inspiron 15 5558 com bateria em 0% / 11,55 V, qualquer queda de energia durante operacoes de disco/particao pode corromper o SSD).";
        return false;
    }
    log().ok(L"carregador AC conectado — seguro para particionar/instalar");
    return true;
}

inline bool disable_fast_startup(Progress& pg) {
    pg.step(10, L"Desativando a Inicialização Rápida do Windows (HiberbootEnabled = 0)...");
    if (g_simulacao) {
        log().info(L"[SIMULACAO] HiberbootEnabled = 0 nao gravado no Registro");
        return true;
    }
    const DWORD zero = 0;
    const LSTATUS st = RegSetKeyValueW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power",
        L"HiberbootEnabled",
        REG_DWORD,
        &zero,
        sizeof(zero));
    if (st == ERROR_SUCCESS) {
        log().ok(L"Inicializacao Rapida desativada no Registro (HiberbootEnabled = 0)");
        return true;
    }
    log().err(fmt(L"falha ao desativar a Inicializacao Rapida no Registro (HiberbootEnabled = 0, codigo %ld)", (long)st));
    return false;
}

inline bool backup_bcd(std::wstring& out_path) {
    const std::wstring dir = program_dir() + L"\\Logs";
    mkdirs(dir);
    SYSTEMTIME st{}; GetLocalTime(&st);
    out_path = fmt(L"%s\\BCD-backup-%04d-%02d-%02d_%02dh%02d.bcd", dir.c_str(), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    Run r = run(sys_exe(L"bcdedit.exe") + L" /export \"" + out_path + L"\"", true, 30000);
    if (r.started && r.code == 0) {
        log().ok(L"backup do menu de boot (BCD) salvo em " + out_path);
        return true;
    }
    log().err(L"nao foi possivel exportar backup do BCD para " + out_path);
    out_path.clear();
    return false;
}

struct UsbDrive { wchar_t letter = 0; std::wstring label, fs; uint64_t total_mb = 0, free_mb = 0; };
inline std::vector<UsbDrive> list_removable_drives() {
    std::vector<UsbDrive> out;
    wchar_t buf[512]{};
    DWORD n = GetLogicalDriveStringsW(511, buf);
    for (const wchar_t* p = buf; p < buf + n && *p; p += wcslen(p) + 1) {
        if (GetDriveTypeW(p) != DRIVE_REMOVABLE) continue;
        wchar_t vol[64]{}, fs[32]{};
        GetVolumeInformationW(p, vol, 63, nullptr, nullptr, nullptr, fs, 31);
        ULARGE_INTEGER avail{}, tot{}, fr{};
        GetDiskFreeSpaceExW(p, &avail, &tot, &fr);
        UsbDrive u; u.letter = p[0]; u.label = vol; u.fs = fs;
        u.total_mb = tot.QuadPart >> 20; u.free_mb = avail.QuadPart >> 20;
        out.push_back(u);
    }
    return out;
}

// Tarefa agendada que copia os relatorios do GiraOS para a Area de Trabalho (GiraOS-Logs) a cada logon.
inline bool install_logs_task() {
    const std::wstring dir = program_dir();
    mkdirs(dir); mkdirs(dir + L"\\Logs");
    harden_program_dir(dir);
    const std::wstring dst = dir + L"\\GiraOS-Setup.exe";
    // A tarefa roda com privilegio maximo: so aponta para um exe DENTRO de Program Files (protegido). Nunca para o
    // exe de Downloads/pendrive, que um usuario comum poderia trocar (elevacao de privilegio). Tres tentativas contra
    // bloqueio transitorio; se nao der, a tarefa nao e criada e o erro do Windows fica no log.
    if (!g_simulacao && _wcsicmp(exe_path().c_str(), dst.c_str()) != 0) {
        bool ok = false;
        for (int t = 0; t < 3 && !ok; ++t) {
            ok = CopyFileW(exe_path().c_str(), dst.c_str(), FALSE) != 0;
            if (!ok) { log().warn(L"copia do Setup para " + dst + L" falhou (erro " + std::to_wstring(GetLastError()) + L"), tentativa " + std::to_wstring(t + 1)); Sleep(700); }
        }
        if (!ok) return false;
    }
    Run r = run(sys_exe(L"schtasks.exe") + L" /Create /F /TN \"GiraOS\\Copiar relatorios\" /SC ONLOGON /RL HIGHEST /TR \"\\\"" + dst + L"\\\" --copiar-logs\"", true, 30000);
    return r.code == 0;
}

// ---------------------------------------------------------------- liberar espaco para reduzir C:
// Cada acao remove um arquivo imovel conhecido (evento 259). Nada de programas de terceiros.
const wchar_t* const GIRAOS_KEY = L"SOFTWARE\\GiraOS\\Setup";
inline std::wstring setup_copy_path() { return program_dir() + L"\\GiraOS-Setup.exe"; }
inline bool copy_setup_to_program_dir() {
    mkdirs(program_dir()); mkdirs(program_dir() + L"\\Logs");
    if (g_simulacao) return true;
    harden_program_dir(program_dir());   // antes da copia: a tarefa /RL HIGHEST aponta para este exe (evita LPE)
    if (_wcsicmp(exe_path().c_str(), setup_copy_path().c_str()) == 0) return true;
    return CopyFileW(exe_path().c_str(), setup_copy_path().c_str(), FALSE) != 0;
}
// Paginacao: guarda o valor original de PagingFiles, deixa C: sem paginacao no proximo boot e agenda o Setup.
inline bool pagefile_off_for_one_boot(std::wstring& err) {
    const wchar_t* MM = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, MM, 0, KEY_READ | KEY_SET_VALUE, &k) != ERROR_SUCCESS) { err = L"sem acesso ao registro (Memory Management)"; return false; }
    std::vector<wchar_t> buf(4096); DWORD type = 0, sz = (DWORD)(buf.size() * sizeof(wchar_t));
    LONG rr = RegQueryValueExW(k, L"PagingFiles", nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &sz);
    if (rr != ERROR_SUCCESS || type != REG_MULTI_SZ) { RegCloseKey(k); err = L"valor PagingFiles ausente"; return false; }
    std::wstring orig(buf.data(), sz / sizeof(wchar_t));
    std::wstring shown = orig; for (auto& c : shown) if (c == 0) c = L'|';
    log().info(L"PagingFiles original: " + shown);
    if (g_simulacao) { RegCloseKey(k); log().info(L"[SIMULACAO] paginacao nao alterada"); return true; }
    HKEY g = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, GIRAOS_KEY, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &g, nullptr) != ERROR_SUCCESS) { RegCloseKey(k); err = L"nao criou HKLM\\SOFTWARE\\GiraOS"; return false; }
    // so guarda o original se ainda nao houver copia (nunca sobrescreve com o valor vazio)
    DWORD t2 = 0, s2 = 0;
    if (RegQueryValueExW(g, L"PagingFilesOriginal", nullptr, &t2, nullptr, &s2) != ERROR_SUCCESS)
        RegSetValueExW(g, L"PagingFilesOriginal", 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(orig.data()), (DWORD)(orig.size() * sizeof(wchar_t)));
    RegCloseKey(g);
    const wchar_t empty[2] = {0, 0};
    rr = RegSetValueExW(k, L"PagingFiles", 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(empty), sizeof empty);
    RegCloseKey(k);
    if (rr != ERROR_SUCCESS) { err = L"nao alterou PagingFiles"; return false; }
    if (!copy_setup_to_program_dir()) { err = L"nao copiou o Setup para " + setup_copy_path(); return false; }
    Run t = run(sys_exe(L"schtasks.exe") + L" /Create /F /TN \"GiraOS\\Retomar instalacao\" /SC ONLOGON /RL HIGHEST /TR \"\\\"" + setup_copy_path() + L"\\\" --retomar\"", true, 30000);
    if (t.code != 0) log().warn(L"tarefa de retomada nao criada: abra C:\\Program Files\\GiraOS\\GiraOS-Setup.exe depois de reiniciar");
    log().ok(L"paginacao de C: desligada para o proximo boot (original guardado em HKLM\\SOFTWARE\\GiraOS\\Setup)");
    return true;
}
// Devolve a paginacao original (vale a partir do proximo boot). Chamado ao terminar ou fechar o Setup.
inline bool pagefile_restore() {
    HKEY g = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, GIRAOS_KEY, 0, KEY_READ | KEY_SET_VALUE, &g) != ERROR_SUCCESS) return false;
    std::vector<wchar_t> buf(4096); DWORD type = 0, sz = (DWORD)(buf.size() * sizeof(wchar_t));
    const bool have = RegQueryValueExW(g, L"PagingFilesOriginal", nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &sz) == ERROR_SUCCESS && type == REG_MULTI_SZ;
    if (!have) { RegCloseKey(g); return false; }
    if (g_simulacao) { RegCloseKey(g); log().info(L"[SIMULACAO] paginacao original nao reescrita"); return true; }
    HKEY k = nullptr; bool ok = false;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        ok = RegSetValueExW(k, L"PagingFiles", 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(buf.data()), sz) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    if (ok) RegDeleteValueW(g, L"PagingFilesOriginal");
    RegCloseKey(g);
    run(sys_exe(L"schtasks.exe") + L" /Delete /F /TN \"GiraOS\\Retomar instalacao\"", true, 30000);
    if (ok) log().ok(L"paginacao original restaurada (vale a partir do proximo boot)"); else log().err(L"nao foi possivel restaurar PagingFiles: Sistema > Config. avancadas > Desempenho > Memoria virtual > Gerenciado pelo sistema");
    return ok;
}

struct FreeResult { bool ran = false, needs_reboot = false; std::wstring what, error; };
// Windows nao registrou o evento 259: tenta as causas comuns uma a uma, consultando o limite depois de cada uma,
// e para quando cabe o minimo do GiraOS. A paginacao (precisa reiniciar) fica por ultimo.
inline bool g_sweep_allow_shadows = false;   // apagar pontos de restauracao: so com confirmacao propria (irreversivel)
inline FreeResult sweep_unknown_blocker(Machine& m) {
    FreeResult R;
    const struct { const wchar_t* what; std::wstring cmd; DWORD ms; bool shadows; } steps[] = {
        {L"hibernação desligada", sys_exe(L"powercfg.exe") + L" /h off", 60000, false},
        {L"diário do NTFS recriado", sys_exe(L"fsutil.exe") + L" usn deletejournal /d /n C:", 600000, false},
        {L"pontos de restauração de C: apagados", sys_exe(L"vssadmin.exe") + L" delete shadows /for=C: /all /quiet", 600000, true},
    };
    for (const auto& s : steps) {
        if (s.shadows && !g_sweep_allow_shadows) { log().info(L"pontos de restauracao mantidos (usuario nao autorizou)"); continue; }
        Run r = run(s.cmd, true, s.ms);
        log().info(fmt(L"%s: código %lu (diferente de 0 costuma ser \"nada para apagar\")", s.what, (unsigned long)r.code));
        if (r.code == 0) R.what += (R.what.empty() ? L"" : L"; ") + std::wstring(s.what);
        if (g_simulacao) continue;
        probe_shrink(m);
        if (data_capacity_mb(m) >= MIN_DATA_MB) {
            R.ran = true;
            R.what += fmt(L" — agora o Windows permite reduzir C: em %s", mb(m.shrink_max).c_str());
            return R;
        }
    }
    std::wstring e;
    if (pagefile_off_for_one_boot(e)) {
        R.ran = R.needs_reboot = true;
        R.what += (R.what.empty() ? L"" : L"; ") + std::wstring(L"paginação de C: desligada até a instalação terminar");
        return R;
    }
    R.error = fmt(L"Nada foi suficiente: o Windows ainda limita C: em %s%s. Reduza C: com um particionador offline (ex.: GParted num pendrive), "
                  L"deixando 1 GB ou mais não alocado; o Setup detecta esse espaço e o usa.", mb(m.shrink_max).c_str(), e.empty() ? L"" : (L" (" + e + L")").c_str());
    return R;
}
// Executa a acao para o bloqueio atual e consulta o limite de novo.
inline FreeResult free_space_for(Machine& m) {
    FreeResult R;
    log().section(L"Liberar espaco para reduzir C:");
    {
        std::wstring ac_err;
        if (!require_ac_charger(m, ac_err)) {
            R.error = ac_err;
            log().err(ac_err);
            return R;
        }
    }
    log().info(fmt(L"antes: limite %s, bloqueio %s (%s)", mb(m.shrink_max).c_str(), blocker_name(m.bkind), m.blocker.file.c_str()));
    switch (m.bkind) {
        case BlockKind::HIBERFIL: { Run r = run(sys_exe(L"powercfg.exe") + L" /h off", true, 60000); R.ran = r.code == 0; R.what = L"hibernação desligada (hiberfil.sys apagado)"; break; }
        case BlockKind::USN: { Run r = run(sys_exe(L"fsutil.exe") + L" usn deletejournal /d /n C:", true, 600000); R.ran = r.code == 0; R.what = L"diário do NTFS recriado"; break; }
        case BlockKind::SHADOW: { Run r = run(sys_exe(L"vssadmin.exe") + L" delete shadows /for=C: /all /quiet", true, 600000); R.ran = r.code == 0; R.what = L"pontos de restauração de C: apagados"; break; }
        case BlockKind::PAGEFILE: { std::wstring e; R.ran = pagefile_off_for_one_boot(e); R.error = e; R.needs_reboot = R.ran; R.what = L"paginação de C: desligada até a instalação terminar"; break; }
        case BlockKind::NONE: R = sweep_unknown_blocker(m); break;
        default: R.error = L"não há solução automática para este arquivo"; break;
    }
    if (!R.ran && R.error.empty()) R.error = L"o comando falhou (veja o log)";
    if (R.ran && !R.needs_reboot && !g_simulacao) probe_shrink(m);
    log().info(fmt(L"depois: limite %s, bloqueio %s", mb(m.shrink_max).c_str(), blocker_name(m.bkind)));
    return R;
}

// ---------------------------------------------------------------- dual boot
inline Outcome install_dual(const Options& o, Machine& m, Progress& pg) {
    Outcome R;
    log().section(L"Instalacao: dual boot (Windows preservado)");
    auto fail = [&](const std::wstring& e) { R.error = e; log().err(e); return R; };
    std::vector<uint8_t> efi; std::wstring from;
    pg.step(3, L"Conferindo o carregador UEFI do GiraOS...");
    if (!load_efi(efi, from)) return fail(L"Carregador BOOTX64.EFI nao encontrado no recurso embutido do GiraOS-Setup.exe.");
    uint8_t sha[32]; Sha256::hash(efi.data(), efi.size(), sha);
    log().info(fmt(L"carregador: %s, %zu bytes, SHA-256 %s", from.c_str(), efi.size(), wide(hex(sha, 32)).c_str()));
    if (!efi_valid(efi)) return fail(L"BOOTX64.EFI invalido (nao e PE32+ x86-64 EFI).");

    { std::wstring ac_err; if (!require_ac_charger(m, ac_err)) return fail(ac_err); }
    {
        PreflightInput pf{};
        pf.simulation = g_simulacao;
        pf.require_gpt = true;
        pf.disk_ok = m.disk.ok && m.c_disk >= 0;
        pf.disk_gpt = m.disk.gpt;
        pf.bl_known = m.bl_known; pf.bitlocker = m.bitlocker;
        pf.sb_known = m.sb_known; pf.secure_boot = m.secure_boot;
        pf.esp_inspected = m.esp_inspected; pf.esp_free = m.esp_free; pf.efi_bytes = efi.size();
        std::wstring pf_err;
        if (!check_install_preflight(pf, pf_err)) return fail(pf_err);
    }
    if (o.disable_fast_startup && !disable_fast_startup(pg) && !g_simulacao)
        return fail(L"Nao foi possivel desativar a Inicializacao Rapida do Windows (HiberbootEnabled = 0). Instalacao abortada por seguranca.");
    pg.step(12, L"Fazendo backup automático do menu de boot do Windows (bcdedit /export)...");
    if (!backup_bcd(R.bcd_backup))
        return fail(L"Falha ao criar backup do menu de boot (BCD). Instalacao abortada antes de alterar o disco.");

    if (!g_simulacao && (!m.disk.ok || m.c_disk < 0 || !m.disk.gpt)) return fail(L"Disco do Windows nao identificado como GPT: nada foi alterado no disco.");
    uint64_t data_mb = o.data_mb;
    // Reinstalar: se ja existe uma particao GIRAOS_DATA com pastas do GiraOS, reaproveita. Antes cada reinstalacao
    // criava outra particao e reduzia C: de novo (3 volumes GIRAOS_DATA no 4.8.1). So cria quando nao ha nenhuma.
    wchar_t DL = 0;
    if (!g_simulacao) {
        std::vector<wchar_t> cands;
        for (wchar_t L : find_labels(L"GIRAOS_DATA")) {
            const std::wstring r = std::wstring(1, L) + L":\\";
            if (GetDriveTypeW(r.c_str()) != DRIVE_FIXED || disk_of_letter(L) != m.c_disk) continue;   // pendrive/outro disco com o mesmo rotulo nao serve
            if (GetFileAttributesW((r + L"giraos_disk").c_str()) != INVALID_FILE_ATTRIBUTES || GetFileAttributesW((r + L"GiraOS-Logs").c_str()) != INVALID_FILE_ATTRIBUTES)
                cands.push_back(L);
        }
        if (!cands.empty()) {
            DL = cands[0];
            if (cands.size() > 1) {
                std::wstring lst; for (wchar_t c : cands) { lst += c; lst += L": "; }
                log().warn(L"ha mais de uma particao GIRAOS_DATA com dados do GiraOS (" + lst + L"); usando " + std::wstring(1, DL) + L":");
            }
        }
    }
    if (DL) {
        data_mb = 0;
        GUID pid{}; int dk = -1; uint64_t off = 0;
        if (!part_of_letter(DL, dk, off, &pid)) return fail(L"Particao GIRAOS_DATA existente, mas o GUID nao pode ser lido: nada foi alterado no disco.");
        R.data_letter = DL;
        R.data_guid = guid_text(pid);
        log().ok(L"reaproveitando a particao GIRAOS_DATA existente em " + std::wstring(1, DL) + L": (disco " + std::to_wstring(dk) + L", GUID " + R.data_guid + L"); nada foi reduzido nem criado");
    } else {
        // 1. espaco: usa nao alocado existente ou reduz C:
        data_mb = o.data_mb;
        if (data_mb < MIN_DATA_MB) data_mb = MIN_DATA_MB;
        if (data_mb > 32000ull) data_mb = 32000ull; // teto FAT32 do diskpart tambem no ramo use_gap
        bool use_gap = m.disk.largest_gap >= data_mb * 1048576ull + (1ull << 20);
        if (!use_gap && !g_simulacao) {
            // o limite muda com o uso do Windows: consulta de novo imediatamente antes de mexer
            pg.step(14, L"Consultando de novo quanto o Windows deixa reduzir C:...");
            probe_shrink(m);
            const uint64_t cap = data_capacity_mb(m);
            if (cap < MIN_DATA_MB) return fail(fmt(L"O Windows só deixa reduzir C: em %s agora (mínimo do GiraOS: %llu MB + %llu MB de folga). Bloqueio: %s. Nada foi alterado no disco.",
                                                  mb(m.shrink_max).c_str(), (unsigned long long)MIN_DATA_MB, (unsigned long long)SHRINK_MARGIN_MB, blocker_name(m.bkind)));
            if (data_mb > cap) { log().warn(fmt(L"tamanho ajustado de %llu MB para %llu MB (novo limite do Windows)", (unsigned long long)data_mb, (unsigned long long)cap)); data_mb = cap; }
        }
        const uint64_t need = data_mb * 1048576ull;
        DL = free_letter(L'G');
        if (!DL) return fail(L"Nenhuma letra de unidade livre para a particao GIRAOS_DATA.");
        std::string sc;
        if (use_gap) {
            pg.step(18, L"Usando espaço não alocado existente (C: intacto)...");
            sc = "select disk " + std::to_string(m.c_disk) + "\n";
        } else {
            if (m.shrink_max && need > m.shrink_max) return fail(fmt(L"O Windows so permite reduzir C: em %s; escolha um tamanho menor.", mb(m.shrink_max).c_str()));
            pg.step(18, fmt(L"Reduzindo C: em %llu MB (o NTFS move os dados com segurança)...", (unsigned long long)data_mb));
            sc = "select volume C\nshrink desired=" + std::to_string(data_mb) + " minimum=" + std::to_string(data_mb) + "\n";
            sc += "select disk " + std::to_string(m.c_disk) + "\n";
        }
        sc += "create partition primary size=" + std::to_string(data_mb) + "\n";
        sc += "format quick fs=fat32 label=GIRAOS_DATA\n";
        sc += std::string("assign letter=") + (char)DL + "\nexit\n";
        pg.step(25, L"Criando a partição GiraOS Data (FAT32, visível no Windows)...");
        Run dp;
        if (!diskpart(sc, dp)) return fail(L"diskpart falhou ao criar a particao (veja a saida completa no log).");
        R.data_letter = DL;
        GUID pid{}; int dk = -1; uint64_t off = 0;
        if (g_simulacao) { CoCreateGuid(&pid); }
        else if (!part_of_letter(DL, dk, off, &pid)) return fail(L"particao criada mas o GUID nao pode ser lido");
        R.data_guid = guid_text(pid);
        if (g_simulacao) log().ok(fmt(L"particao GIRAOS_DATA em %c: (simulada), GUID de teste %s", DL, R.data_guid.c_str()));
        else log().ok(fmt(L"particao GIRAOS_DATA em %c: (disco %d, inicio %llu), GUID %s", DL, dk, (unsigned long long)off, R.data_guid.c_str()));
    }
    m.disk = read_disk(m.c_disk);
    log().block(L"Disco depois da particao", describe_disk(m.disk));

    if (o.restore_point) {
        // depois da reducao: a copia de sombra do ponto de restauracao e um arquivo imovel e diminuiria o limite
        pg.step(34, L"Criando ponto de restauração do Windows...");
        Run r = run(sys_exe(L"WindowsPowerShell\\v1.0\\powershell.exe") + L" -NoProfile -ExecutionPolicy Bypass -Command \"Checkpoint-Computer -Description 'Antes do boot GiraOS' -RestorePointType MODIFY_SETTINGS\"", true, 300000);
        if (r.code != 0) log().warn(L"ponto de restauracao nao criado (Protecao do Sistema desligada ou limite de 24 h) — seguindo");
    }
    pg.step(40, L"Preparando /disco e GiraOS-Logs na partição de dados...");
    const std::wstring root = fmt(L"%c:\\", DL);
    mkdirs(root + L"giraos_disk"); mkdirs(root + L"GiraOS-Logs");
    const char* leia = "Particao de dados do GiraOS Elite.\r\n\r\ngiraos_disk\\  = arquivos do /disco do GiraOS (nao apague)\r\nGiraOS-Logs\\  = relatorios de diagnostico (diagnostico-*.md, ultimo.md, acpi\\*.aml)\r\n\r\nOs relatorios tambem sao copiados para C:\\GiraOS\\Logs a cada logon do Windows.\r\n";
    write_file(root + L"LEIA-ME.txt", leia, strlen(leia));

    // 2. ESP
    pg.step(52, L"Montando a partição EFI...");
    wchar_t E = mount_esp();
    if (!E) return fail(L"Nao foi possivel montar a particao EFI (mountvol /S).");
    const std::wstring esp = fmt(L"%c:\\", E);
    log().ok(fmt(L"ESP montada em %c:", E));
    pg.step(60, L"Gravando \\EFI\\GiraOS\\BOOTX64.EFI (\\EFI\\Microsoft intocado)...");
    mkdirs(esp + L"EFI\\GiraOS"); mkdirs(esp + L"EFI\\GiraOS\\logs");
    bool w = write_file(esp + L"EFI\\GiraOS\\BOOTX64.EFI", efi.data(), efi.size());
    std::string cfg = cfg_text(o, R.data_guid, false);
    { std::string shown = cfg; size_t p = shown.find("senha="); if (p != std::string::npos) shown.replace(p + 6, shown.find('\n', p) - p - 6, "(registro PBKDF2 omitido)"); log().block(L"giraos.cfg gravado", wide(shown)); }
    w = write_file(esp + L"EFI\\GiraOS\\giraos.cfg", cfg.data(), cfg.size()) && w;
    auto abort_esp = [&](const std::wstring& msg) {
        if (!g_simulacao) {
            DeleteFileW((esp + L"EFI\\GiraOS\\BOOTX64.EFI").c_str());
            DeleteFileW((esp + L"EFI\\GiraOS\\giraos.cfg").c_str());
        }
        unmount_esp(E);
        pagefile_restore();
        return fail(msg + L" Arquivos parciais na ESP removidos; use o modo Remover se desejar desfazer GIRAOS_DATA.");
    };
    if (!w) return abort_esp(L"Falha ao gravar na particao EFI.");
    pg.step(68, L"Verificando SHA-256 do carregador gravado...");
    if (!g_simulacao) {
        std::vector<uint8_t> back; uint8_t s2[32];
        if (!read_all(esp + L"EFI\\GiraOS\\BOOTX64.EFI", back)) return abort_esp(L"Releitura do carregador falhou.");
        Sha256::hash(back.data(), back.size(), s2);
        if (memcmp(sha, s2, 32) != 0) return abort_esp(L"SHA-256 do carregador gravado diverge.");
    }
    log().ok(L"SHA-256 do carregador na ESP confere");

    // 3. entrada de boot do firmware
    pg.step(78, L"Registrando \"GiraOS Elite\" no gerenciador de boot do firmware...");
    for (auto& old : bcd_find_giraos()) { log().info(L"removendo entrada antiga " + old); run(sys_exe(L"bcdedit.exe") + L" /delete " + old, true, 30000); }
    Run c = run(sys_exe(L"bcdedit.exe") + L" /copy {bootmgr} /d \"GiraOS Elite\"", true, 30000);
    R.bcd_id = g_simulacao ? L"{00000000-0000-0000-0000-000000000000}" : bcd_guid(c.out);
    if (R.bcd_id.empty()) log().warn(L"bcdedit nao devolveu o identificador; no Dell use F2 -> Boot Sequence -> Add Boot Option (\\EFI\\GiraOS\\BOOTX64.EFI) ou F12");
    else {
        Run r_path = run(sys_exe(L"bcdedit.exe") + L" /set " + R.bcd_id + L" path \\EFI\\GiraOS\\BOOTX64.EFI", true, 30000);
        if (r_path.code != 0) log().warn(L"bcdedit /set path retornou erro; verifique no firmware Dell (F2 -> Boot Sequence)");
        Run r_ord = o.reboot_firmware_first
            ? run(sys_exe(L"bcdedit.exe") + L" /set {fwbootmgr} displayorder " + R.bcd_id + L" /addfirst", true, 30000)
            : run(sys_exe(L"bcdedit.exe") + L" /set {fwbootmgr} displayorder " + R.bcd_id + L" /addlast", true, 30000);
        if (r_ord.code != 0) log().warn(L"bcdedit displayorder retornou erro; use F12 no boot ou F2 -> Boot Sequence");
        log().ok(L"entrada de firmware " + R.bcd_id + L" -> \\EFI\\GiraOS\\BOOTX64.EFI");
    }
    run(sys_exe(L"bcdedit.exe") + L" /enum firmware", false, 30000);
    unmount_esp(E);

    pagefile_restore();
    if (o.logs_task) { pg.step(90, L"Agendando a cópia dos relatórios para a Área de Trabalho (GiraOS-Logs)..."); if (install_logs_task()) log().ok(L"tarefa \"GiraOS\\Copiar relatorios\" criada (a cada logon)"); }
    pg.step(100, L"Pronto.");
    R.ok = true;
    R.summary = fmt(L"GiraOS Elite 4.8.3 instalado ao lado do Windows. Partição %c: (GIRAOS_DATA, %llu MB; 0 = reaproveitada). Menu de boot por %d s. Se não aparecer no Dell: F2 → Boot Sequence → Add Boot Option (\\EFI\\GiraOS\\BOOTX64.EFI).",
                    DL, (unsigned long long)data_mb, o.menu_seconds);
    return R;
}

// ---------------------------------------------------------------- substituir o Windows
// O disco em uso pelo Windows nao pode ser apagado por ele mesmo. O Setup grava o GiraOS na ESP
// com instalador=1, e no proximo boot o Instalador do GiraOS abre para apagar o disco inteiro.
inline Outcome install_replace(const Options& o, Machine& m, Progress& pg) {
    Outcome R;
    log().section(L"Instalacao: substituir o Windows (etapa no Windows)");
    auto fail = [&](const std::wstring& e) { R.error = e; log().err(e); return R; };
    std::vector<uint8_t> efi; std::wstring from;
    pg.step(5, L"Conferindo o carregador UEFI do GiraOS...");
    if (!load_efi(efi, from) || !efi_valid(efi)) return fail(L"Carregador BOOTX64.EFI ausente ou invalido.");
    uint8_t sha[32]; Sha256::hash(efi.data(), efi.size(), sha);
    { std::wstring ac_err; if (!require_ac_charger(m, ac_err)) return fail(ac_err); }
    {
        PreflightInput pf{};
        pf.simulation = g_simulacao;
        pf.require_gpt = false;
        pf.bl_known = m.bl_known; pf.bitlocker = m.bitlocker;
        pf.sb_known = m.sb_known; pf.secure_boot = m.secure_boot;
        pf.esp_inspected = m.esp_inspected; pf.esp_free = m.esp_free; pf.efi_bytes = efi.size();
        std::wstring pf_err;
        if (!check_install_preflight(pf, pf_err)) return fail(pf_err);
    }
    if (!disable_fast_startup(pg) && !g_simulacao)
        return fail(L"Nao foi possivel desativar a Inicializacao Rapida do Windows (HiberbootEnabled = 0). Instalacao abortada por seguranca.");
    pg.step(18, L"Fazendo backup automático do menu de boot do Windows (bcdedit /export)...");
    if (!backup_bcd(R.bcd_backup))
        return fail(L"Falha ao criar backup do menu de boot (BCD). Operacao abortada por seguranca.");
    pg.step(25, L"Montando a partição EFI...");
    wchar_t E = mount_esp(); if (!E) return fail(L"Nao foi possivel montar a particao EFI.");
    const std::wstring esp = fmt(L"%c:\\", E);
    pg.step(45, L"Gravando o GiraOS na partição EFI...");
    mkdirs(esp + L"EFI\\GiraOS");
    std::string cfg = cfg_text(o, L"", true);
    bool w = write_file(esp + L"EFI\\GiraOS\\BOOTX64.EFI", efi.data(), efi.size()) && write_file(esp + L"EFI\\GiraOS\\giraos.cfg", cfg.data(), cfg.size());
    if (!w) { unmount_esp(E); return fail(L"Falha ao gravar na ESP."); }
    if (!g_simulacao) {
        std::vector<uint8_t> back; uint8_t s2[32];
        if (!read_all(esp + L"EFI\\GiraOS\\BOOTX64.EFI", back)) { DeleteFileW((esp + L"EFI\\GiraOS\\BOOTX64.EFI").c_str()); unmount_esp(E); return fail(L"Releitura do carregador na ESP falhou."); }
        Sha256::hash(back.data(), back.size(), s2);
        if (memcmp(sha, s2, 32) != 0) { DeleteFileW((esp + L"EFI\\GiraOS\\BOOTX64.EFI").c_str()); unmount_esp(E); return fail(L"SHA-256 do carregador na ESP diverge."); }
    }
    pg.step(70, L"Configurando o próximo boot para o Instalador do GiraOS...");
    for (auto& old : bcd_find_giraos()) run(sys_exe(L"bcdedit.exe") + L" /delete " + old, true, 30000);
    Run c = run(sys_exe(L"bcdedit.exe") + L" /copy {bootmgr} /d \"GiraOS Elite (Instalador)\"", true, 30000);
    R.bcd_id = g_simulacao ? L"{00000000-0000-0000-0000-000000000000}" : bcd_guid(c.out);
    if (!R.bcd_id.empty()) {
        run(sys_exe(L"bcdedit.exe") + L" /set " + R.bcd_id + L" path \\EFI\\GiraOS\\BOOTX64.EFI", true, 30000);
        run(sys_exe(L"bcdedit.exe") + L" /set {fwbootmgr} displayorder " + R.bcd_id + L" /addfirst", true, 30000);
        run(sys_exe(L"bcdedit.exe") + L" /set {fwbootmgr} bootsequence " + R.bcd_id, true, 30000);
    }
    unmount_esp(E);
    (void)m;
    pg.step(100, L"Pronto.");
    R.ok = true;
    R.summary = L"Ao reiniciar, o GiraOS abre o Instalador: escolha o disco e confirme para apagar o Windows. Até confirmar, nada é apagado (o menu ainda oferece o Windows).";
    return R;
}

// ---------------------------------------------------------------- pendrive Live USB (sem tocar no SSD)
inline Outcome install_live_usb(const Options& o, Progress& pg) {
    Outcome R;
    log().section(L"Criacao de Pendrive Live USB (SSD e Windows intocados)");
    auto fail = [&](const std::wstring& e) { R.error = e; log().err(e); return R; };
    std::vector<uint8_t> efi; std::wstring from;
    pg.step(8, L"Conferindo o carregador UEFI do GiraOS...");
    if (!load_efi(efi, from) || !efi_valid(efi)) return fail(L"Carregador BOOTX64.EFI ausente ou inválido.");
    uint8_t sha[32]; Sha256::hash(efi.data(), efi.size(), sha);
    log().info(fmt(L"carregador: %s, %zu bytes, SHA-256 %s", from.c_str(), efi.size(), wide(hex(sha, 32)).c_str()));

    pg.step(25, L"Localizando pendrive USB removível...");
    wchar_t U = o.usb_letter;
    if (!U) {
        auto usbs = list_removable_drives();
        if (!usbs.empty()) U = usbs[0].letter;
    }
    if (!U && g_simulacao) U = L'E';
    if (!U) return fail(L"Nenhum pendrive USB removível detectado. Conecte um pendrive formatado em FAT32 e tente novamente (o SSD interno não será alterado).");
    if (!g_simulacao) {
        const std::wstring rtest = fmt(L"%c:\\", U);
        if (GetDriveTypeW(rtest.c_str()) != DRIVE_REMOVABLE)
            return fail(fmt(L"A unidade %c: não é um pendrive removível. Operação cancelada por segurança.", U));
        wchar_t fs_name[32]{};
        if (!GetVolumeInformationW(rtest.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fs_name, 32) ||
            _wcsicmp(fs_name, L"FAT32") != 0)
            return fail(fmt(L"A unidade %c: usa '%s' em vez de FAT32. Formate o pendrive em FAT32 para boot UEFI.", U, fs_name[0] ? fs_name : L"desconhecido"));
    }
    R.data_letter = U;
    const std::wstring root = fmt(L"%c:\\", U);
    pg.step(45, fmt(L"Preparando \\EFI\\BOOT\\BOOTX64.EFI no pendrive %c:...", U));
    mkdirs(root + L"EFI\\BOOT");
    mkdirs(root + L"giraos_disk");
    mkdirs(root + L"GiraOS-Logs");
    std::string cfg = cfg_text(o, L"", false, true);
    bool w = write_file(root + L"EFI\\BOOT\\BOOTX64.EFI", efi.data(), efi.size());
    w = write_file(root + L"EFI\\BOOT\\giraos.cfg", cfg.data(), cfg.size()) && w;
    const char* leia = "Pendrive Live USB do GiraOS Elite v4.8.3.\r\n\r\nReinicie o Dell Inspiron 15 5558, pressione F12 no logo da Dell e selecione este pendrive em UEFI Boot.\r\nO SSD interno e o Windows permanecem intactos.\r\n";
    write_file(root + L"LEIA-ME.txt", leia, strlen(leia));
    if (!w) return fail(fmt(L"Falha ao gravar no pendrive %c:. Verifique se está formatado em FAT32 e sem proteção contra gravação.", U));

    pg.step(78, L"Verificando SHA-256 do carregador no pendrive...");
    if (!g_simulacao) {
        std::vector<uint8_t> back; uint8_t s2[32];
        if (!read_all(root + L"EFI\\BOOT\\BOOTX64.EFI", back)) return fail(L"Releitura do carregador no pendrive falhou.");
        Sha256::hash(back.data(), back.size(), s2);
        if (memcmp(sha, s2, 32) != 0) return fail(L"SHA-256 do carregador no pendrive diverge.");
    }
    log().ok(fmt(L"Pendrive Live USB pronto em %c: (SHA-256 conferido)", U));
    pg.step(100, L"Pronto.");
    R.ok = true;
    R.summary = fmt(L"Pendrive Live USB criado em %c: sem alterar o SSD nem o Windows. Reinicie, pressione F12 no logo da Dell e escolha o pendrive em UEFI.", U);
    return R;
}

// ---------------------------------------------------------------- remover
inline Outcome uninstall(const Machine& m, Progress& pg, bool extend_c) {
    Outcome R;
    log().section(L"Remocao do GiraOS");
    auto fail = [&](const std::wstring& e) { R.error = e; log().err(e); return R; };
    { std::wstring ac_err; if (!require_ac_charger(m, ac_err)) return fail(ac_err); }
    pg.step(6, L"Fazendo backup automático do menu de boot (bcdedit /export)...");
    if (!backup_bcd(R.bcd_backup))
        return fail(L"Falha ao criar backup do menu de boot (BCD). Remocao abortada por seguranca.");
    pg.step(14, L"Removendo entradas de boot do GiraOS...");
    for (auto& id : bcd_find_giraos()) run(sys_exe(L"bcdedit.exe") + L" /delete " + id, true, 30000);
    pg.step(35, L"Lendo GUID esperado em \\EFI\\GiraOS\\giraos.cfg e removendo \\EFI\\GiraOS...");
    std::wstring expected_guid;
    if (wchar_t E = mount_esp()) {
        std::vector<uint8_t> cfg_raw;
        if (read_all(fmt(L"%c:\\EFI\\GiraOS\\giraos.cfg", E), cfg_raw)) {
            std::string cfg_s(cfg_raw.begin(), cfg_raw.end());
            size_t gp = cfg_s.find("dados=");
            if (gp != std::string::npos) {
                size_t ge = cfg_s.find('\n', gp);
                std::string gval = cfg_s.substr(gp + 6, ge == std::string::npos ? std::string::npos : ge - (gp + 6));
                while (!gval.empty() && (gval.back() == '\r' || gval.back() == ' ')) gval.pop_back();
                expected_guid = wide(gval);
            }
        }
        run(sys_exe(L"cmd.exe") + L" /c rmdir /s /q " + fmt(L"%c:\\EFI\\GiraOS", E), true, 60000);
        unmount_esp(E);
    }
    pg.step(60, L"Removendo a partição GIRAOS_DATA...");
    // todas as particoes com o rotulo: so se remove a que passa nas verificacoes (GUID do giraos.cfg)
    const std::vector<wchar_t> datas = find_labels(L"GIRAOS_DATA");
    const bool ambiguo = datas.size() > 1 && expected_guid.empty();   // sem o GUID nao ha como escolher entre elas
    if (datas.empty()) log().info(L"particao GIRAOS_DATA nao encontrada (ja removida?)");
    if (ambiguo) log().warn(L"ha mais de uma particao GIRAOS_DATA e o GUID do giraos.cfg nao foi lido: nenhuma sera removida");
    for (wchar_t D : datas) {
        const std::wstring droot = fmt(L"%c:\\", D);
        const UINT dtype = GetDriveTypeW(droot.c_str());
        const int dk = disk_of_letter(D);
        const int c_dk = disk_of_letter(L'C');
        GUID pid{}; int pdk = -1; uint64_t poff = 0;
        const bool guid_ok = g_simulacao || expected_guid.empty() ||
            (part_of_letter(D, pdk, poff, &pid) && _wcsicmp(guid_text(pid).c_str(), expected_guid.c_str()) == 0);
        if (ambiguo || D == L'C' || D == L'c' || dtype != DRIVE_FIXED || dk < 0 || c_dk < 0 || dk != c_dk || !guid_ok) {
            log().warn(fmt(L"volume %c: com rotulo GIRAOS_DATA ignorado por seguranca (tipo=%u, disco=%d, disco C:=%d, guid_ok=%d)", D, dtype, dk, c_dk, guid_ok ? 1 : 0));
        } else {
            std::string sc = std::string("select volume ") + (char)D + "\ndelete partition\n";
            if (extend_c) sc += "select volume C\nextend\n";
            sc += "exit\n";
            Run r;
            if (!diskpart(sc, r))
                return fail(fmt(L"Falha no diskpart ao remover a particao GIRAOS_DATA (%c:). Veja o log completo.", D));
            break;   // so a verificada
        }
    }
    pg.step(85, L"Removendo a tarefa agendada...");
    run(sys_exe(L"schtasks.exe") + L" /Delete /F /TN \"GiraOS\\Copiar relatorios\"", true, 30000);
    pg.step(100, L"Pronto.");
    R.ok = true;
    R.summary = L"GiraOS removido. O Windows inicia direto, como antes. Os relatórios em C:\\Program Files\\GiraOS\\Logs foram mantidos.";
    return R;
}

// ---------------------------------------------------------------- copia de relatorios (--copiar-logs)
// Destino que ja e junction/symlink: nao escreve nele (a tarefa de copia roda com privilegio alto).
inline bool destino_reparse(const std::wstring& p) { const DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT); }
inline int copy_tree(const std::wstring& src, const std::wstring& dst) {
    if (destino_reparse(dst)) return 0;
    int n = 0; mkdirs(dst);
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((src + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        std::wstring nm = fd.cFileName; if (nm == L"." || nm == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue; // bloqueia symlinks/junctions
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) n += copy_tree(src + L"\\" + nm, dst + L"\\" + nm);
        else if (CopyFileW((src + L"\\" + nm).c_str(), (dst + L"\\" + nm).c_str(), FALSE)) ++n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}
inline int copy_logs() {
    // v4.8.2: Area de Trabalho do usuario que loga (GiraOS-Logs), como nas versoes anteriores
    wchar_t up[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH);
    const std::wstring dst = std::wstring(up[0] ? up : L"C:\\Users\\Public") + L"\\Desktop\\GiraOS-Logs";
    if (destino_reparse(dst)) return 0;   // Area de Trabalho com junction: nao escreve (a tarefa roda com privilegio alto)
    mkdirs(dst);
    int n = 0;
    std::wstring note;
    // todas as particoes GIRAOS_DATA (antiga e atual podem coexistir); cada uma vai para a subpasta da sua letra
    const std::vector<wchar_t> datas = find_labels(L"GIRAOS_DATA");
    for (wchar_t D : datas) { int k = copy_tree(fmt(L"%c:\\GiraOS-Logs", D), dst + L"\\" + std::wstring(1, D)); n += k; note += fmt(L"GIRAOS_DATA (%c:): %d arquivo(s)\r\n", D, k); }
    if (datas.empty()) note += L"GIRAOS_DATA: nao encontrada\r\n";
    if (wchar_t E = mount_esp()) { int k = copy_tree(fmt(L"%c:\\EFI\\GiraOS\\logs", E), dst + L"\\ESP"); n += k; note += fmt(L"ESP: %d arquivo(s)\r\n", k); unmount_esp(E); }
    SYSTEMTIME t; GetLocalTime(&t);
    std::wstring line = fmt(L"%04d-%02d-%02d %02d:%02d copia de relatorios: %d arquivo(s)\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, n) + note;
    if (FILE* f = _wfopen((dst + L"\\copia-de-relatorios.txt").c_str(), L"ab")) { std::string u = utf8(line); fwrite(u.data(), 1, u.size(), f); fclose(f); }
    return n;
}

} // namespace gs
