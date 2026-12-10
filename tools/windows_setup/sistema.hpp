#pragma once
// GiraOS Setup para Windows — camada de sistema: registro detalhado, execucao de comandos,
// leitura do hardware/discos e as verificacoes. Sem interface (testavel por --autoteste).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <winioctl.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <cwchar>
#include "analise.hpp"

namespace gs {

// ---------------------------------------------------------------- utilitarios
inline std::wstring fmt(const wchar_t* f, ...) {
    wchar_t b[4096]; va_list a; va_start(a, f); _vsnwprintf(b, 4095, f, a); va_end(a); b[4095] = 0; return b;
}
inline std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0'); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr); return s;
}
inline std::wstring wide(const std::string& s, UINT cp = CP_UTF8) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(cp, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(cp, 0, s.c_str(), (int)s.size(), &w[0], n); return w;
}
inline std::wstring gb(uint64_t bytes) { return fmt(L"%.1f GB", bytes / 1e9); }
inline std::wstring guid_text(const GUID& g, bool braces = false) {
    wchar_t b[64];
    swprintf(b, 64, L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", (unsigned long)g.Data1, g.Data2, g.Data3,
             g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return braces ? L"{" + std::wstring(b) + L"}" : std::wstring(b);
}
inline std::wstring lower(std::wstring s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }
inline bool has(const std::wstring& s, const wchar_t* n) { return lower(s).find(lower(n)) != std::wstring::npos; }

// ---------------------------------------------------------------- registro (log)
// Markdown com carimbo [hh:mm:ss.mmm], gravado a cada linha (se o programa cair, o log fica).
class Log {
public:
    void open(const std::wstring& dir, const std::wstring& prefix) {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        SYSTEMTIME t; GetLocalTime(&t);
        path_ = dir + L"\\" + prefix + fmt(L"-%04d-%02d-%02d_%02dh%02d.md", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
        f_ = _wfopen(path_.c_str(), L"ab");
        t0_ = GetTickCount64();
    }
    void raw(const std::wstring& s) {
        EnterCriticalSection(&cs_);
        std::string u = utf8(s);
        all_ += u;
        if (f_) { fwrite(u.data(), 1, u.size(), f_); fflush(f_); }
        LeaveCriticalSection(&cs_);
    }
    // nivel: 0 info, 1 ok, 2 aviso, 3 erro
    void line(int lvl, const std::wstring& s) {
        SYSTEMTIME t; GetLocalTime(&t);
        static const wchar_t* tag[] = {L"INFO ", L"OK   ", L"AVISO", L"ERRO "};
        raw(fmt(L"    [%02d:%02d:%02d.%03d] %s %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, tag[lvl & 3], s.c_str()));
        if (lvl == 2) ++warns;
        if (lvl == 3) ++errs;
        EnterCriticalSection(&cs_);
        ui_lines_.push_back({lvl, s});
        LeaveCriticalSection(&cs_);
    }
    void info(const std::wstring& s) { line(0, s); }
    void ok(const std::wstring& s) { line(1, s); }
    void warn(const std::wstring& s) { line(2, s); }
    void err(const std::wstring& s) { line(3, s); }
    void section(const std::wstring& title) { raw(L"\n## " + title + L"\n\n"); }
    void block(const std::wstring& title, const std::wstring& body) {
        std::wstring b = body; for (size_t p; (p = b.find(L"```")) != std::wstring::npos;) b.replace(p, 3, L"'''");
        raw(L"\n**" + title + L"**\n\n```text\n" + b + (b.empty() || b.back() != L'\n' ? L"\n" : L"") + L"```\n\n");
    }
    std::vector<std::pair<int, std::wstring>> lines() { EnterCriticalSection(&cs_); auto v = ui_lines_; LeaveCriticalSection(&cs_); return v; }
    const std::wstring& path() const { return path_; }
    uint64_t ms() const { return GetTickCount64() - t0_; }
    int warns = 0, errs = 0;
    Log() { InitializeCriticalSection(&cs_); }
private:
    CRITICAL_SECTION cs_;
    FILE* f_ = nullptr;
    std::wstring path_;
    std::string all_;
    uint64_t t0_ = 0;
    std::vector<std::pair<int, std::wstring>> ui_lines_;
};
inline Log& log() { static Log l; return l; }

// ---------------------------------------------------------------- comandos
struct Run { DWORD code = 0xFFFFFFFF; std::wstring out; bool started = false; DWORD ms = 0; };

inline bool g_simulacao = false;

// Executa e captura stdout+stderr (texto OEM do console -> UTF-16). `muda` = altera o sistema.
inline Run run(const std::wstring& cmdline, bool muda, DWORD timeout_ms = 180000) {
    Run r;
    if (muda && g_simulacao) {
        log().info(L"[SIMULACAO] nao executado: " + cmdline);
        r.code = 0; r.started = true; r.out = L"(simulacao)"; return r;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    CreatePipe(&rd, &wr, &sa, 0);
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring c = cmdline;
    const DWORD t0 = GetTickCount();
    r.started = CreateProcessW(nullptr, &c[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    std::string bytes;
    if (r.started) {
        char buf[4096]; DWORD n;
        while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n) bytes.append(buf, n);
        if (WaitForSingleObject(pi.hProcess, timeout_ms) == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); bytes += "\n(tempo limite esgotado)\n"; }
        GetExitCodeProcess(pi.hProcess, &r.code);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
    CloseHandle(rd);
    r.ms = GetTickCount() - t0;
    r.out = wide(bytes, CP_OEMCP);
    std::wstring clean; for (wchar_t ch : r.out) if (ch != L'\r') clean += ch;
    r.out = clean;
    log().block(fmt(L"Comando: `%s` -> codigo %ld em %lu ms%s", cmdline.c_str(), (long)r.code, (unsigned long)r.ms, r.started ? L"" : L" (NAO INICIOU)"), r.out);
    return r;
}
inline std::wstring sysdir() { wchar_t b[MAX_PATH]; GetSystemDirectoryW(b, MAX_PATH); return b; }
inline std::wstring sys_exe(const wchar_t* exe) { return L"\"" + sysdir() + L"\\" + exe + L"\""; }

// ---------------------------------------------------------------- registro do Windows
inline bool reg_dword(HKEY root, const wchar_t* key, const wchar_t* val, DWORD& out) {
    DWORD sz = sizeof out, type = 0;
    return RegGetValueW(root, key, val, RRF_RT_REG_DWORD, &type, &out, &sz) == ERROR_SUCCESS;
}
inline std::wstring reg_str(HKEY root, const wchar_t* key, const wchar_t* val) {
    wchar_t b[512]; DWORD sz = sizeof b;
    if (RegGetValueW(root, key, val, RRF_RT_REG_SZ, nullptr, b, &sz) != ERROR_SUCCESS) return L"";
    return b;
}

// ---------------------------------------------------------------- discos
struct Part {
    int number = 0; uint64_t offset = 0, length = 0;
    bool gpt = false; GUID type{}, id{}; std::wstring name, kind;
    wchar_t letter = 0;
};
struct Disk {
    bool ok = false; int number = -1; bool gpt = false; uint64_t size = 0;
    std::wstring model; std::vector<Part> parts;
    uint64_t largest_gap = 0, gap_offset = 0;
};

inline const GUID GUID_ESP = {0xC12A7328, 0xF81F, 0x11D2, {0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B}};
inline const GUID GUID_MSR = {0xE3C9E316, 0x0B5C, 0x4DB8, {0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE}};
inline const GUID GUID_BASIC = {0xEBD0A0A2, 0xB9E5, 0x4433, {0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7}};
inline const GUID GUID_WINRE = {0xDE94BBA4, 0x06D1, 0x4D40, {0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC}};

inline int disk_of_letter(wchar_t L) {
    std::wstring p = fmt(L"\\\\.\\%c:", L);
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    VOLUME_DISK_EXTENTS ex{}; DWORD n = 0; int d = -1;
    if (DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &ex, sizeof ex, &n, nullptr) && ex.NumberOfDiskExtents >= 1) d = (int)ex.Extents[0].DiskNumber;
    CloseHandle(h);
    return d;
}
inline bool part_of_letter(wchar_t L, int& disk, uint64_t& offset, GUID* id = nullptr) {
    std::wstring p = fmt(L"\\\\.\\%c:", L);
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    PARTITION_INFORMATION_EX pi{}; DWORD n = 0;
    bool ok = DeviceIoControl(h, IOCTL_DISK_GET_PARTITION_INFO_EX, nullptr, 0, &pi, sizeof pi, &n, nullptr);
    VOLUME_DISK_EXTENTS ex{};
    disk = -1;
    if (DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &ex, sizeof ex, &n, nullptr) && ex.NumberOfDiskExtents) disk = (int)ex.Extents[0].DiskNumber;
    CloseHandle(h);
    if (!ok) return false;
    offset = (uint64_t)pi.StartingOffset.QuadPart;
    if (id && pi.PartitionStyle == PARTITION_STYLE_GPT) *id = pi.Gpt.PartitionId;
    return true;
}

inline Disk read_disk(int number) {
    Disk d; d.number = number;
    std::wstring p = fmt(L"\\\\.\\PhysicalDrive%d", number);
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return d;
    DISK_GEOMETRY_EX geo{}; DWORD n = 0;
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geo, sizeof geo, &n, nullptr)) d.size = (uint64_t)geo.DiskSize.QuadPart;
    std::vector<uint8_t> buf(sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 128 * sizeof(PARTITION_INFORMATION_EX));
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0, buf.data(), (DWORD)buf.size(), &n, nullptr)) {
        auto* L = reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buf.data());
        d.gpt = L->PartitionStyle == PARTITION_STYLE_GPT;
        for (DWORD i = 0; i < L->PartitionCount; ++i) {
            const PARTITION_INFORMATION_EX& e = L->PartitionEntry[i];
            if (e.PartitionLength.QuadPart == 0) continue;
            if (!d.gpt && e.Mbr.PartitionType == 0) continue;
            Part pt; pt.number = (int)e.PartitionNumber; pt.offset = (uint64_t)e.StartingOffset.QuadPart; pt.length = (uint64_t)e.PartitionLength.QuadPart;
            if (d.gpt) {
                pt.gpt = true; pt.type = e.Gpt.PartitionType; pt.id = e.Gpt.PartitionId; pt.name = e.Gpt.Name;
                pt.kind = IsEqualGUID(pt.type, GUID_ESP) ? L"ESP (EFI)" : IsEqualGUID(pt.type, GUID_MSR) ? L"MSR" : IsEqualGUID(pt.type, GUID_WINRE) ? L"Recuperacao" : IsEqualGUID(pt.type, GUID_BASIC) ? L"Dados basicos" : L"Outro";
            } else pt.kind = fmt(L"MBR tipo 0x%02X", e.Mbr.PartitionType);
            d.parts.push_back(pt);
        }
        d.ok = true;
    }
    STORAGE_PROPERTY_QUERY q{}; q.PropertyId = StorageDeviceProperty; q.QueryType = PropertyStandardQuery;
    uint8_t sb[1024]{};
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, sb, sizeof sb, &n, nullptr)) {
        auto* sd = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(sb);
        if (sd->ProductIdOffset && sd->ProductIdOffset < sizeof sb) d.model = wide(reinterpret_cast<char*>(sb + sd->ProductIdOffset), CP_ACP);
        while (!d.model.empty() && d.model.back() == L' ') d.model.pop_back();
    }
    CloseHandle(h);
    // letras de unidade
    for (wchar_t L = L'C'; L <= L'Z'; ++L) {
        int dk; uint64_t off;
        if (part_of_letter(L, dk, off) && dk == number) for (auto& pt : d.parts) if (pt.offset == off) pt.letter = L;
    }
    // maior intervalo livre (alinhado a 1 MiB; ignora os 34 setores finais da GPT de backup)
    std::vector<std::pair<uint64_t, uint64_t>> used;
    for (auto& pt : d.parts) used.push_back({pt.offset, pt.offset + pt.length});
    std::sort(used.begin(), used.end());
    uint64_t cur = 1ull << 20, endu = d.size > (1ull << 20) ? d.size - (1ull << 20) : 0;
    for (auto& u : used) { if (u.first > cur && u.first - cur > d.largest_gap) { d.largest_gap = u.first - cur; d.gap_offset = cur; } if (u.second > cur) cur = u.second; }
    if (endu > cur && endu - cur > d.largest_gap) { d.largest_gap = endu - cur; d.gap_offset = cur; }
    return d;
}

inline std::wstring describe_disk(const Disk& d) {
    std::wstring s = fmt(L"Disco %d: %s, %s, %s\n", d.number, d.model.c_str(), gb(d.size).c_str(), d.gpt ? L"GPT" : L"MBR");
    for (auto& p : d.parts)
        s += fmt(L"  part %d  %-14s inicio %12llu  tamanho %10s  %c%c  nome \"%s\"  id %s\n", p.number, p.kind.c_str(), (unsigned long long)p.offset,
                 gb(p.length).c_str(), p.letter ? p.letter : L' ', p.letter ? L':' : L' ', p.name.c_str(), p.gpt ? guid_text(p.id).c_str() : L"-");
    s += fmt(L"  maior espaco nao alocado: %s em %llu\n", gb(d.largest_gap).c_str(), (unsigned long long)d.gap_offset);
    return s;
}

inline wchar_t free_letter(wchar_t from = L'S') {
    DWORD m = GetLogicalDrives();
    for (wchar_t L = from; L <= L'Z'; ++L) if (!(m & (1u << (L - L'A')))) return L;
    for (wchar_t L = L'G'; L < from; ++L) if (!(m & (1u << (L - L'A')))) return L;
    return 0;
}
// Todas as letras (C..Z) cujo rotulo de volume e 'label', na ordem das letras.
inline std::vector<wchar_t> find_labels(const wchar_t* label) {
    std::vector<wchar_t> out;
    DWORD m = GetLogicalDrives();
    for (wchar_t L = L'C'; L <= L'Z'; ++L) {
        if (!(m & (1u << (L - L'A')))) continue;
        wchar_t root[4] = {L, L':', L'\\', 0}, name[64] = L"";
        if (GetVolumeInformationW(root, name, 64, nullptr, nullptr, nullptr, nullptr, 0) && _wcsicmp(name, label) == 0) out.push_back(L);
    }
    return out;
}

// ---------------------------------------------------------------- verificacoes
struct Check { std::wstring name, detail; int level = 0; bool blocking = false; };   // 0 ok 1 aviso 2 falha

// Tamanhos da particao GIRAOS_DATA (MB). O GiraOS roda da ESP; a particao guarda /disco e relatorios.
constexpr uint64_t MIN_DATA_MB = 1024, REC_DATA_MB = 4096, MAX_DATA_MB = 32000, SHRINK_MARGIN_MB = 128;

struct Machine {
    std::wstring maker, product, bios, bios_date, cpu, windows, sku;
    uint64_t ram = 0;
    bool uefi = false, secure_boot = false, sb_known = false, bitlocker = false, bl_known = false, bl_enc = false, fast_startup = false, admin = false;
    bool is_5558 = false;
    int c_disk = -1; uint64_t c_free = 0, c_size = 0;
    // reducao de C: (diskpart querymax + evento 259 do Desfragmentador)
    bool shrink_queried = false; uint64_t shrink_max = 0;
    Blocker blocker; BlockKind bkind = BlockKind::NONE;
    // ESP
    bool esp_found = false, esp_inspected = false; uint64_t esp_size = 0, esp_free = 0, esp_giraos = 0; bool esp_giraos_same = false;
    std::wstring esp_dirs;
    std::vector<std::wstring> bcd_old;          // entradas de firmware "GiraOS" ja existentes
    std::vector<uint8_t> efi_ref;               // carregador embutido (para comparar com o da ESP)
    bool hibernation = false;
    // energia
    SYSTEM_POWER_STATUS pw{};
    bool pw_known = false;
    Battery bat;
    Disk disk;
    bool fake = false;                          // maquina de teste (--maquina-teste): nada e consultado no Windows
};

inline bool is_admin() {
    BOOL a = FALSE; PSID g = nullptr; SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &g)) { CheckTokenMembership(nullptr, g, &a); FreeSid(g); }
    return a;
}

inline std::wstring windows_version() {
    typedef LONG(WINAPI * Rtl)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW v{}; v.dwOSVersionInfoSize = sizeof v;
    if (auto f = (Rtl)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&v);
    std::wstring name = reg_str(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
    std::wstring disp = reg_str(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
    if (v.dwBuildNumber >= 22000 && has(name, L"Windows 10")) name.replace(name.find(L"10"), 2, L"11");
    return fmt(L"%s %s (build %lu.%lu.%lu)", name.empty() ? L"Windows" : name.c_str(), disp.c_str(), v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
}

inline std::wstring mb(uint64_t bytes) { return bytes >= 10ull * 1000000000ull ? gb(bytes) : fmt(L"%llu MB", (unsigned long long)(bytes / 1048576ull)); }

// Le um arquivo de texto (UTF-16 com BOM ou UTF-8).
inline std::wstring read_text(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return L"";
    std::string b; char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) b.append(buf, n);
    fclose(f);
    if (b.size() >= 2 && (uint8_t)b[0] == 0xFF && (uint8_t)b[1] == 0xFE) return std::wstring(reinterpret_cast<const wchar_t*>(b.data() + 2), (b.size() - 2) / 2);
    if (b.size() >= 3 && (uint8_t)b[0] == 0xEF && (uint8_t)b[1] == 0xBB && (uint8_t)b[2] == 0xBF) b.erase(0, 3);
    return wide(b);
}

// ---------------------------------------------------------------- sondagens (so leitura)
// Quanto o Windows deixa reduzir C: e, pelo evento 259, QUAL arquivo impede reduzir mais.
inline Run run_pipe_stdin(const std::wstring& cmd_in, const std::string& stdin_data, DWORD timeout_ms = 180000) {
    Run r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_rd = nullptr, in_wr = nullptr, out_rd = nullptr, out_wr = nullptr;
    if (!CreatePipe(&in_rd, &in_wr, &sa, 0)) return r;
    SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
    if (!CreatePipe(&out_rd, &out_wr, &sa, 0)) { CloseHandle(in_rd); CloseHandle(in_wr); return r; }
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = in_rd; si.hStdOutput = out_wr; si.hStdError = out_wr;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdbuf(cmd_in.begin(), cmd_in.end()); cmdbuf.push_back(0);
    BOOL ok = CreateProcessW(nullptr, cmdbuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(in_rd); CloseHandle(out_wr);
    if (!ok) { CloseHandle(in_wr); CloseHandle(out_rd); return r; }
    DWORD written = 0;
    if (!stdin_data.empty()) WriteFile(in_wr, stdin_data.data(), static_cast<DWORD>(stdin_data.size()), &written, nullptr);
    CloseHandle(in_wr);
    std::string raw; char buf[1024]; DWORD got = 0;
    while (ReadFile(out_rd, buf, sizeof(buf), &got, nullptr) && got > 0) raw.append(buf, got);
    CloseHandle(out_rd);
    WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    r.started = true; r.code = code; r.out = wide(raw);
    return r;
}

inline void probe_shrink(Machine& m) {
    // [P1-diskpart] Pipe anonimo stdin (sem arquivo temporario em %TEMP% — elimina TOCTOU).
    Run q = run_pipe_stdin(sys_exe(L"diskpart.exe"), "select volume C\nshrink querymax\nexit\n", 180000);
    m.shrink_queried = q.started && q.code == 0;
    m.shrink_max = parse_querymax(q.out);
    Run ev = run(sys_exe(L"wevtutil.exe") + L" qe Application \"/q:*[System[Provider[@Name='Microsoft-Windows-Defrag'] and (EventID=259)]]\" /c:1 /rd:true /f:xml", false, 30000);
    m.blocker = parse_defrag259(ev.out);
    wchar_t vol[64] = L"";
    GetVolumeNameForVolumeMountPointW(L"C:\\", vol, 64);       // \\?\Volume{...}\ .
    std::wstring cvol = vol; if (!cvol.empty() && cvol.back() == L'\\') cvol.pop_back();
    std::wstring bvol = m.blocker.volume; if (!bvol.empty() && bvol.back() == L'\\') bvol.pop_back();
    if (m.blocker.ok && !cvol.empty() && _wcsicmp(cvol.c_str(), bvol.c_str()) != 0) {
        log().info(L"evento 259 encontrado e de outro volume (" + bvol + L"), ignorado");
        m.blocker = Blocker{};
    }
    m.bkind = classify_blocker(m.blocker.file);
    DWORD hib = 0; m.hibernation = reg_dword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Power", L"HibernateEnabled", hib) && hib;
    log().block(L"Analise da reducao de C:", fmt(L"limite do Windows (querymax): %s (%llu bytes)\nvolume de C:: %s\nultimo arquivo imovel (evento 259): %s\n  classificado como: %s\n  ultimo cluster: 0x%llx  alvo: 0x%llx  flags: %s\nhibernacao: %s\nsolucao automatica: %s\n",
        mb(m.shrink_max).c_str(), (unsigned long long)m.shrink_max, cvol.c_str(), m.blocker.ok ? m.blocker.file.c_str() : L"(evento nao registrado pelo Windows)", blocker_name(m.bkind),
        (unsigned long long)m.blocker.last_cluster, (unsigned long long)m.blocker.target, m.blocker.flags.c_str(), m.hibernation ? L"ligada" : L"desligada",
        *blocker_fix(m.bkind) ? blocker_fix(m.bkind) : L"(nenhuma sem programas de terceiros)"));
}

// Monta a ESP numa letra livre so para LER (espaco livre, GiraOS ja presente) e desmonta em seguida.
inline void probe_esp(Machine& m) {
    m.esp_found = false;
    for (auto& p : m.disk.parts) if (p.gpt && IsEqualGUID(p.type, GUID_ESP)) { m.esp_found = true; m.esp_size = p.length; }
    if (!m.esp_found) return;
    wchar_t L = 0; bool mounted_here = false;
    for (wchar_t c = L'D'; c <= L'Z' && !L; ++c)
        if (GetFileAttributesW(fmt(L"%c:\\EFI\\Microsoft\\Boot\\bootmgfw.efi", c).c_str()) != INVALID_FILE_ATTRIBUTES) L = c;
    if (!L) {
        L = free_letter(L'S');
        if (!L) return;
        Run r = run(sys_exe(L"mountvol.exe") + fmt(L" %c: /S", L), false, 30000);   // leitura: desmontada logo abaixo
        if (r.code != 0) return;
        mounted_here = true;
    }
    const std::wstring root = fmt(L"%c:\\", L);
    ULARGE_INTEGER fb{}, tb{}, tf{};
    if (GetDiskFreeSpaceExW(root.c_str(), &fb, &tb, &tf)) { m.esp_free = fb.QuadPart; m.esp_inspected = true; }
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((root + L"EFI\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) { do { std::wstring n = fd.cFileName; if (n != L"." && n != L"..") m.esp_dirs += (m.esp_dirs.empty() ? L"" : L", ") + n; } while (FindNextFileW(h, &fd)); FindClose(h); }
    const std::wstring g = root + L"EFI\\GiraOS\\BOOTX64.EFI";
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(g.c_str(), GetFileExInfoStandard, &fa)) {
        m.esp_giraos = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        if (!m.efi_ref.empty() && m.esp_giraos == m.efi_ref.size()) {
            if (FILE* f = _wfopen(g.c_str(), L"rb")) {
                std::vector<uint8_t> b(m.efi_ref.size());
                m.esp_giraos_same = fread(b.data(), 1, b.size(), f) == b.size() && b == m.efi_ref;
                fclose(f);
            }
        }
    }
    log().block(L"Particao EFI (ESP)", fmt(L"tamanho: %s\nlivre: %s\npastas em \\EFI: %s\n\\EFI\\GiraOS\\BOOTX64.EFI: %s\n", mb(m.esp_size).c_str(), mb(m.esp_free).c_str(), m.esp_dirs.c_str(),
        m.esp_giraos ? (fmt(L"%llu bytes, ", (unsigned long long)m.esp_giraos) + (m.esp_giraos_same ? L"igual ao deste Setup" : L"versao diferente (sera substituido)")).c_str() : L"ausente"));
    if (mounted_here) run(sys_exe(L"mountvol.exe") + fmt(L" %c: /D", L), false, 30000);
}

inline std::vector<std::wstring> bcd_firmware_giraos(std::wstring* out_text = nullptr) {
    std::vector<std::wstring> ids;
    Run r = run(sys_exe(L"bcdedit.exe") + L" /enum firmware", false, 30000);
    if (out_text) *out_text = r.out;
    std::wstring cur;
    size_t pos = 0;
    while (pos < r.out.size()) {
        size_t e = r.out.find(L'\n', pos); if (e == std::wstring::npos) e = r.out.size();
        std::wstring ln = r.out.substr(pos, e - pos); pos = e + 1;
        size_t a = ln.find(L'{'), b = ln.find(L'}', a == std::wstring::npos ? 0 : a);
        std::wstring g = (a != std::wstring::npos && b != std::wstring::npos && b - a == 37) ? ln.substr(a, 38) : L"";
        if (!g.empty() && (has(ln, L"identifier") || has(ln, L"identificador"))) cur = g;
        if ((has(ln, L"description") || has(ln, L"descri")) && has(ln, L"GiraOS") && !cur.empty()) { ids.push_back(cur); cur.clear(); }
    }
    return ids;
}

// powercfg /batteryreport /xml: capacidade de projeto x carga total atual (desgaste) e ciclos.
inline void probe_battery(Machine& m) {
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    const std::wstring x = std::wstring(tmp) + L"giraos_bateria.xml";
    DeleteFileW(x.c_str());
    run(sys_exe(L"powercfg.exe") + L" /batteryreport /xml /output \"" + x + L"\"", false, 60000);
    const std::wstring xml = read_text(x);
    DeleteFileW(x.c_str());
    m.bat = parse_battery_xml(xml);
    if (m.bat.ok)
        log().block(L"Bateria (powercfg /batteryreport)", fmt(L"id: %s\nfabricante: %s\nquimica: %s\nserie: %s\ncapacidade de projeto: %llu mWh\ncarga total atual: %llu mWh\nsaude: %.1f%%\nciclos: %ld%s\n",
            m.bat.name.c_str(), m.bat.maker.c_str(), m.bat.chem.c_str(), m.bat.serial.c_str(), (unsigned long long)m.bat.design, (unsigned long long)m.bat.full,
            m.bat.design ? 100.0 * (double)m.bat.full / (double)m.bat.design : 0.0, m.bat.cycles, m.bat.cycles == 0 ? L" (0 = nao informado pela bateria)" : L""));
    else log().info(L"relatorio de bateria indisponivel (sem bateria ou powercfg falhou)");
}

// ---------------------------------------------------------------- avaliacao (pura: so le o Machine)
inline std::vector<Check> eval_identity(const Machine& m) {
    std::vector<Check> v;
    v.push_back({L"Computador", (m.maker.empty() && m.product.empty() ? std::wstring(L"não identificado (BIOS não informa fabricante/modelo)") : m.maker + L" " + m.product) + (m.is_5558 ? L" — perfil Inspiron 15 5558 reconhecido" : L""), 0, false});
    v.push_back({L"Permissão de administrador", m.admin ? L"concedida" : L"ausente: clique com o botão direito > Executar como administrador", m.admin ? 0 : 2, true});
    v.push_back({L"Modo de inicialização", m.uefi ? L"UEFI" : L"BIOS legado (CSM): no setup (F2) mude Boot List Option para UEFI", m.uefi ? 0 : 2, true});
    v.push_back({L"Secure Boot", !m.sb_known ? L"não informado pelo Windows" : m.secure_boot ? L"LIGADO: antes de reiniciar, desligue em F2 > Secure Boot (o GiraOS não é assinado pela Microsoft)" : L"desligado",
                 !m.sb_known ? 1 : m.secure_boot ? 2 : 0, false});
    v.push_back({L"BitLocker", m.bitlocker ? L"ATIVO em C: — guarde a chave de recuperação (aka.ms/myrecoverykey): mudar a ordem de boot pode pedi-la" :
                 m.bl_enc ? L"C: criptografado (proteção suspensa)" : m.bl_known ? L"desligado" : L"não foi possível consultar (manage-bde)", m.bitlocker ? 1 : m.bl_known ? 0 : 1, false});
    v.push_back({L"Inicialização Rápida", m.fast_startup ? L"ligada: o instalador desliga (evita disco 'meio hibernado' entre os sistemas)" : L"desligada", m.fast_startup ? 1 : 0, false});
    return v;
}

// Maior particao de dados possivel agora (MB), considerando espaco nao alocado e o limite de reducao.
inline uint64_t data_capacity_mb(const Machine& m) {
    const uint64_t gap = m.disk.largest_gap / 1048576ull, shr = m.shrink_max / 1048576ull;
    const uint64_t g = gap > 2 ? gap - 2 : 0, s = shr > SHRINK_MARGIN_MB ? shr - SHRINK_MARGIN_MB : 0;
    return std::min<uint64_t>(std::max(g, s), MAX_DATA_MB);
}

inline std::vector<Check> eval_disk(const Machine& m) {
    std::vector<Check> v;
    v.push_back({L"Disco do Windows", m.disk.ok ? fmt(L"disco %d (%s), %s, %s", m.c_disk, m.disk.model.c_str(), gb(m.disk.size).c_str(), m.disk.gpt ? L"GPT" : L"MBR") :
                 L"não foi possível ler a tabela de partições", m.disk.ok && m.disk.gpt ? 0 : 2, true});
    if (m.disk.ok) {
        std::wstring d; int lvl = 0; bool block = false;
        const uint64_t need = m.efi_ref.size() + (1ull << 20);
        if (!m.esp_found) { d = L"não encontrada no disco do Windows"; lvl = 2; block = true; }
        else if (!m.esp_inspected) { d = fmt(L"encontrada (%s); não foi possível ver o espaço livre (mountvol)", mb(m.esp_size).c_str()); lvl = 1; }
        else {
            const uint64_t avail = m.esp_free + m.esp_giraos;
            d = fmt(L"%s, %s livres", mb(m.esp_size).c_str(), mb(m.esp_free).c_str());
            if (avail < need) { d += fmt(L" — faltam %s para o GiraOS (%s)", mb(need - avail).c_str(), mb(need).c_str()); lvl = 2; block = true; }
        }
        if (m.esp_giraos) d += m.esp_giraos_same ? L"; GiraOS já gravado (mesma versão)" : L"; GiraOS anterior será atualizado";
        if (!m.bcd_old.empty()) d += fmt(L"; %zu entrada(s) antiga(s) no firmware serão substituídas", m.bcd_old.size());
        v.push_back({L"Partição EFI (ESP)", d, lvl, block});
    }
    v.push_back({L"Espaço livre (C:)", gb(m.c_free) + L" livres de " + gb(m.c_size), m.c_free > 12ull * 1000000000ull ? 0 : 1, false});
    // reducao
    if (m.disk.largest_gap >= (MIN_DATA_MB + 2) * 1048576ull)
        v.push_back({L"Espaço para o GiraOS", gb(m.disk.largest_gap) + L" não alocado no disco — usado sem mexer em C:", 0, false});
    else if (!m.shrink_max)
        v.push_back({L"Redução de C: permitida", m.shrink_queried ? L"o diskpart não informou o limite — será consultado de novo antes de mexer no disco" : L"diskpart não respondeu", 1, false});
    else {
        const uint64_t cap = data_capacity_mb(m);
        std::wstring d = L"até " + mb(m.shrink_max) + L" (limite do Windows)";
        int lvl = cap >= REC_DATA_MB ? 0 : cap >= MIN_DATA_MB ? 1 : 2;
        if (lvl) {
            d += L" — trava: " + std::wstring(blocker_name(m.bkind));
            if (*blocker_fix(m.bkind)) d += L" (solução na próxima página)";
        }
        v.push_back({L"Redução de C: permitida", d, lvl, false});
    }
    return v;
}

inline std::vector<Check> eval_power(const Machine& m) {
    std::vector<Check> v;
    std::wstring d = !m.pw_known ? L"não informado" : m.pw.ACLineStatus == 1 ? L"carregador ligado" : m.pw.ACLineStatus == 0 ? L"na bateria" : L"estado desconhecido";
    const bool has_bat = m.pw_known && !(m.pw.BatteryFlag & 128) && m.pw.BatteryFlag != 255;
    if (has_bat && m.pw.BatteryLifePercent <= 100) d += fmt(L", bateria %d%%", m.pw.BatteryLifePercent);
    const bool charging = m.pw_known && (m.pw.BatteryFlag & 8) != 0;
    int lvl = 0;
    bool block_ac = false;
    if (!m.pw_known || m.pw.ACLineStatus != 1) {
        d += L" — CONECTE O CARREGADOR AC antes de instalar (fail-closed: estado desconhecido ou na bateria; risco de desligamento e corrupção do SSD, crítico no Inspiron 5558 com bateria em 0% / 11,55 V)";
        lvl = 2;
        block_ac = true;
    } else if (has_bat && !charging && m.pw.BatteryLifePercent < 95) {
        d += L" — NÃO carrega: carregador sem chip de ID Dell (pino central)";
        lvl = 1;
        if (m.pw.BatteryLifePercent <= 5) d += L". Alerta Dell Inspiron 5558 (bateria em 0% / 11,55 V): mantenha o carregador AC firme durante toda a instalação";
    } else if (charging) {
        d += L", carregando";
    }
    v.push_back({L"Energia (AC obrigatório)", d, lvl, block_ac});
    if (m.bat.ok) {
        const double h = m.bat.design ? 100.0 * (double)m.bat.full / (double)m.bat.design : 0;
        std::wstring b = fmt(L"%s%s%s: saúde %.0f%% (%.1f de %.1f Wh)", m.bat.name.c_str(), m.bat.maker.empty() ? L"" : L" · ", m.bat.maker.c_str(), h, m.bat.full / 1000.0, m.bat.design / 1000.0);
        if (m.bat.cycles > 0) b += fmt(L", %ld ciclos", m.bat.cycles);
        int bl = 0;
        if (m.bat.full == 0) { b += L" — a bateria não informa carga total: pode estar morta; o carregador pode não ser o único problema"; bl = 1; }
        else if (h < 50) { b += L" — muito desgastada: mesmo com o carregador certo vai durar pouco"; bl = 1; }
        else if (h < 80) { b += L" — desgastada"; bl = 1; }
        v.push_back({L"Bateria", b, bl, false});
    }
    return v;
}

// Executa sondagem + avaliacao por grupos; `cb` recebe cada verificacao assim que fica pronta (animacao).
template <typename CB>
inline std::vector<Check> run_checks(Machine& m, CB&& cb) {
    std::vector<Check> out;
    auto emit = [&](const std::vector<Check>& v) {
        for (auto& c : v) { out.push_back(c); cb(c); log().line(c.level == 0 ? 1 : c.level == 1 ? 2 : 3, c.name + L": " + c.detail); }
    };
    log().section(m.fake ? L"Verificacoes do sistema (MAQUINA DE TESTE — dados fixos, nada consultado)" : L"Verificacoes do sistema");
    if (!m.fake) {
        const wchar_t* BIOS = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
        m.maker = reg_str(HKEY_LOCAL_MACHINE, BIOS, L"SystemManufacturer");
        m.product = reg_str(HKEY_LOCAL_MACHINE, BIOS, L"SystemProductName");
        m.sku = reg_str(HKEY_LOCAL_MACHINE, BIOS, L"SystemSKU");
        m.bios = reg_str(HKEY_LOCAL_MACHINE, BIOS, L"BIOSVersion");
        m.bios_date = reg_str(HKEY_LOCAL_MACHINE, BIOS, L"BIOSReleaseDate");
        m.cpu = reg_str(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
        m.windows = windows_version();
        MEMORYSTATUSEX ms{sizeof ms}; GlobalMemoryStatusEx(&ms); m.ram = ms.ullTotalPhys;
        m.is_5558 = has(m.product, L"5558");
        m.admin = is_admin();
        FIRMWARE_TYPE ft = FirmwareTypeUnknown;
        typedef BOOL(WINAPI * GFT)(PFIRMWARE_TYPE);
        if (auto f = (GFT)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetFirmwareType")) f(&ft);
        if (ft == FirmwareTypeUnknown) {   // alternativa: variavel inexistente devolve ERROR_INVALID_FUNCTION em BIOS legado
            GetFirmwareEnvironmentVariableW(L"", L"{00000000-0000-0000-0000-000000000000}", nullptr, 0);
            ft = GetLastError() == ERROR_INVALID_FUNCTION ? FirmwareTypeBios : FirmwareTypeUefi;
        }
        m.uefi = ft == FirmwareTypeUefi;
        DWORD sb = 0;
        m.sb_known = reg_dword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", L"UEFISecureBootEnabled", sb);
        m.secure_boot = sb != 0;
        Run bl = run(sys_exe(L"manage-bde.exe") + L" -status C:", false, 30000);
        m.bl_known = bl.started && bl.code == 0;
        m.bitlocker = has(bl.out, L"Protection On") || has(bl.out, L"Proteção Ativada") || has(bl.out, L"Proteção ativada");
        m.bl_enc = has(bl.out, L"Fully Encrypted") || has(bl.out, L"Totalmente Criptografado") || has(bl.out, L"Encryption in Progress") || has(bl.out, L"Criptografia em Andamento");
        DWORD hb = 0;
        m.fast_startup = reg_dword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power", L"HiberbootEnabled", hb) && hb;
    }
    log().block(L"Maquina", fmt(L"Fabricante: %s\nModelo: %s\nSKU: %s\nBIOS: %s de %s\nCPU: %s\nRAM: %s\nWindows: %s\n", m.maker.c_str(), m.product.c_str(), m.sku.c_str(),
                                m.bios.c_str(), m.bios_date.c_str(), m.cpu.c_str(), gb(m.ram).c_str(), m.windows.c_str()));
    emit(eval_identity(m));

    if (!m.fake) {
        ULARGE_INTEGER fb{}, tb{}, tf{};
        GetDiskFreeSpaceExW(L"C:\\", &fb, &tb, &tf);
        m.c_free = fb.QuadPart; m.c_size = tb.QuadPart;
        m.c_disk = disk_of_letter(L'C');
        if (m.c_disk >= 0) m.disk = read_disk(m.c_disk);
    }
    log().block(L"Disco do Windows", m.disk.ok ? describe_disk(m.disk) : L"(layout ilegivel)");
    if (!m.fake) {
        if (m.disk.ok) probe_esp(m);
        m.bcd_old = bcd_firmware_giraos();
        if (m.disk.largest_gap < (MIN_DATA_MB + 2) * 1048576ull) probe_shrink(m);
    }
    emit(eval_disk(m));

    if (!m.fake) { m.pw_known = GetSystemPowerStatus(&m.pw) != 0; probe_battery(m); }
    emit(eval_power(m));
    return out;
}

// Maquina de teste = o Inspiron 5558 do relatorio real de 2026-12-07 (para conferir a interface sem tocar no PC).
inline void fake_inspiron5558(Machine& m) {
    m = Machine{};
    m.fake = true;
    m.maker = L"Dell Inc."; m.product = L"Inspiron 5558"; m.sku = L"06AE"; m.bios = L"A18"; m.bios_date = L"12/30/2019";
    m.cpu = L"Intel(R) Core(TM) i3-5005U CPU @ 2.00GHz"; m.ram = 8500000000ull; m.windows = L"Windows 10 Pro 22H2 (build 10.0.19045)";
    m.is_5558 = true; m.admin = true; m.uefi = true; m.sb_known = true; m.secure_boot = false; m.bl_known = true; m.fast_startup = true;
    m.c_disk = 0; m.c_free = 184800000000ull; m.c_size = 231300000000ull;
    Disk& d = m.disk; d.ok = true; d.number = 0; d.gpt = true; d.size = 240057409536ull; d.model = L"Patriot Burst";
    auto add = [&](int n, uint64_t off, uint64_t len, GUID t, const wchar_t* k, wchar_t l) { Part p; p.number = n; p.offset = off; p.length = len; p.gpt = true; p.type = t; p.kind = k; p.letter = l; d.parts.push_back(p); };
    add(1, 1048576ull, 523239424ull, GUID_WINRE, L"Recuperacao", 0);
    add(2, 524288000ull, 103809024ull, GUID_ESP, L"ESP (EFI)", 0);
    add(3, 628097024ull, 16777216ull, GUID_MSR, L"MSR", 0);
    add(4, 644874240ull, 231327399936ull, GUID_BASIC, L"Dados basicos", L'C');
    add(5, 231972274176ull, 8083472384ull, GUID_BASIC, L"Dados basicos", L'D');
    d.largest_gap = 0; d.gap_offset = 240055746560ull;
    m.esp_found = true; m.esp_inspected = true; m.esp_size = 103809024ull; m.esp_free = 71000000ull; m.esp_dirs = L"Boot, Microsoft, GiraOS";
    m.esp_giraos = 8358912ull; m.esp_giraos_same = false;
    m.bcd_old = {L"{7ab24048-f2cb-11f0-a6e4-cf1be9b5b7c1}", L"{7ab24049-f2cb-11f0-a6e4-cf1be9b5b7c1}"};
    m.shrink_queried = true; m.shrink_max = 1538ull * 1048576ull;
    m.blocker.ok = true; m.blocker.volume = L"\\\\?\\Volume{4bfbfb71-3770-4bff-8299-376bfe61b605}"; m.blocker.file = L"\\pagefile.sys::$DATA"; m.blocker.flags = L"P---D";
    m.bkind = classify_blocker(m.blocker.file);
    m.pw_known = true; m.pw.ACLineStatus = 1; m.pw.BatteryFlag = 4 /*critica*/; m.pw.BatteryLifePercent = 0;
}

} // namespace gs
