#pragma once
// GiraOS Setup para Windows — leitura das saidas das ferramentas do Windows, sem depender do idioma.
// Funcoes puras (so std::wstring): cobertas pelo --autoteste com saidas reais em pt-BR, en-US, es-ES e de-DE.
#include <string>
#include <vector>
#include <cstdint>
#include <cwctype>
#include <cwchar>

namespace gs {

// ---------------------------------------------------------------- numeros com unidade
// "1538 MB", "1.538 MB", "1 538 MB", "12,5 GB", "12.5 GB" -> bytes. `p` aponta para o primeiro digito.
inline bool parse_size_at(const std::wstring& s, size_t p, uint64_t& bytes, size_t* end = nullptr) {
    bytes = 0;
    if (p >= s.size() || !iswdigit(s[p])) return false;

    std::wstring tok;
    size_t i = p;
    while (i < s.size() && (iswdigit(s[i]) || s[i] == L'.' || s[i] == L',' || s[i] == L' ' || s[i] == 0xA0 || s[i] == 0x202F)) {
        if ((s[i] == L' ' || s[i] == 0xA0 || s[i] == 0x202F) && !(i + 1 < s.size() && iswdigit(s[i + 1]))) break;
        tok += s[i++];
    }
    while (i < s.size() && (s[i] == L' ' || s[i] == 0xA0 || s[i] == 0x202F)) ++i;
    if (i >= s.size() || i + 1 >= s.size()) return false;

    const wchar_t u0 = (wchar_t)towupper(s[i]);
    const wchar_t u1 = (wchar_t)towupper(s[i + 1]);
    if (u1 != L'B') return false;
    const uint64_t mul = u0 == L'K' ? 1024ull : u0 == L'M' ? (1024ull * 1024ull) :
                         u0 == L'G' ? (1024ull * 1024ull * 1024ull) :
                         u0 == L'T' ? (1024ull * 1024ull * 1024ull * 1024ull) : 0ull;
    if (mul == 0) return false;

    // O último separador com exatamente três dígitos à direita é agrupamento de milhar;
    // os demais casos são decimais. O cálculo abaixo é inteiro e saturado: nunca converte
    // double fora da faixa de uint64_t.
    std::wstring digits;
    int dec_pos = -1;
    size_t last_sep = std::wstring::npos;
    for (size_t k = 0; k < tok.size(); ++k)
        if (tok[k] == L'.' || tok[k] == L',') last_sep = k;
    for (size_t k = 0; k < tok.size(); ++k) {
        if (iswdigit(tok[k])) digits += tok[k];
        else if (k == last_sep) {
            size_t after = 0;
            for (size_t j = k + 1; j < tok.size() && iswdigit(tok[j]); ++j) ++after;
            if (after != 3) dec_pos = (int)digits.size();
        }
    }
    if (digits.empty()) return false;

    const size_t whole_end = dec_pos < 0 ? digits.size() : (size_t)dec_pos;
    uint64_t whole = 0;
    for (size_t k = 0; k < whole_end; ++k) {
        const uint64_t d = (uint64_t)(digits[k] - L'0');
        if (whole > (UINT64_MAX - d) / 10ull) return false;
        whole = whole * 10ull + d;
    }
    if (whole > UINT64_MAX / mul) return false;
    uint64_t result = whole * mul;

    if (dec_pos >= 0) {
        const size_t frac_len = digits.size() - (size_t)dec_pos;
        // Precisão maior que seis casas não é emitida pelo DiskPart e é rejeitada em vez
        // de truncada silenciosamente.
        if (frac_len == 0 || frac_len > 6) return false;
        uint64_t frac = 0, denom = 1;
        for (size_t k = (size_t)dec_pos; k < digits.size(); ++k) {
            const uint64_t d = (uint64_t)(digits[k] - L'0');
            if (frac > (UINT64_MAX - d) / 10ull) return false;
            frac = frac * 10ull + d;
            denom *= 10ull;
        }
        if (frac > UINT64_MAX / mul) return false;
        const uint64_t scaled = frac * mul;
        const uint64_t frac_bytes = (scaled + denom / 2ull) / denom;
        if (result > UINT64_MAX - frac_bytes) return false;
        result += frac_bytes;
    }

    bytes = result;
    if (end) *end = i + 2;
    return true;
}

// Saida de "diskpart: shrink querymax". Procura, depois do ultimo ':' de cada linha, "N unidade";
// se houver "(N MB)" usa o valor entre parenteses (mais preciso). Devolve 0 se nao achar.
//   pt-BR: "O número máximo de bytes recuperáveis é: 1538 MB"
//   en-US: "The maximum number of reclaimable bytes is:  1538 MB"
//   algumas versoes: "...: 12 GB (12345 MB)"
inline uint64_t parse_querymax(const std::wstring& out) {
    uint64_t best = 0;
    size_t pos = 0;
    while (pos <= out.size()) {
        size_t e = out.find(L'\n', pos); if (e == std::wstring::npos) e = out.size();
        std::wstring ln = out.substr(pos, e - pos); pos = e + 1;
        const size_t c = ln.rfind(L':');
        if (c == std::wstring::npos) continue;
        const std::wstring tail = ln.substr(c + 1);
        uint64_t v = 0, vp = 0; bool got = false;
        for (size_t i = 0; i < tail.size(); ++i) {
            if (!iswdigit(tail[i]) || (i > 0 && (iswdigit(tail[i - 1]) || tail[i - 1] == L'.' || tail[i - 1] == L','))) continue;
            size_t end = 0; uint64_t b = 0;
            if (!parse_size_at(tail, i, b, &end)) continue;
            const bool paren = i > 0 && tail[i - 1] == L'(';
            if (paren) vp = b; else if (!got) { v = b; got = true; }
            i = end;
        }
        if (vp) best = vp; else if (got) best = v;
        if (pos > out.size()) break;
    }
    return best;
}

// ---------------------------------------------------------------- evento 259 (Microsoft-Windows-Defrag)
// "wevtutil qe Application /q:... /f:xml" — EventData: volume, arquivo, ultimo cluster, alvo, flags, fase.
struct Blocker { bool ok = false; std::wstring volume, file, flags; uint64_t last_cluster = 0, target = 0; };
inline std::wstring xml_unescape(std::wstring s) {
    const wchar_t* from[] = {L"&lt;", L"&gt;", L"&quot;", L"&apos;", L"&amp;"};
    const wchar_t* to[] = {L"<", L">", L"\"", L"'", L"&"};
    for (int k = 0; k < 5; ++k) for (size_t p; (p = s.find(from[k])) != std::wstring::npos;) s.replace(p, wcslen(from[k]), to[k]);
    return s;
}
inline bool hex_u64(const std::wstring& s, uint64_t& out) {
    out = 0;
    size_t i = (s.size() > 2 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) ? 2 : 0;
    if (i == s.size()) return false;
    uint64_t v = 0;
    for (; i < s.size(); ++i) {
        const wchar_t c = s[i];
        const int d = iswdigit(c) ? c - L'0' : (c >= L'a' && c <= L'f') ? c - L'a' + 10 :
                      (c >= L'A' && c <= L'F') ? c - L'A' + 10 : -1;
        if (d < 0 || v > (UINT64_MAX - (uint64_t)d) / 16ull) return false;
        v = v * 16ull + (uint64_t)d;
    }
    out = v;
    return true;
}
inline Blocker parse_defrag259(const std::wstring& xml) {
    Blocker b;
    const size_t ev = xml.find(L"<EventData");
    if (ev == std::wstring::npos) return b;
    const size_t evend = xml.find(L"</EventData>", ev);
    std::vector<std::wstring> data;
    size_t p = ev;
    while (data.size() < 8) {
        size_t a = xml.find(L"<Data", p);
        while (a != std::wstring::npos && a + 5 < xml.size() &&
               !iswspace(xml[a + 5]) && xml[a + 5] != L'>' && xml[a + 5] != L'/')
            a = xml.find(L"<Data", a + 5);
        if (a == std::wstring::npos || (evend != std::wstring::npos && a > evend)) break;
        size_t gt = xml.find(L'>', a); if (gt == std::wstring::npos) break;
        if (xml[gt - 1] == L'/') { data.push_back(L""); p = gt + 1; continue; }
        size_t z = xml.find(L"</Data>", gt); if (z == std::wstring::npos) break;
        data.push_back(xml_unescape(xml.substr(gt + 1, z - gt - 1)));
        p = z + 7;
    }
    if (data.size() < 2) return b;
    b.volume = data[0]; b.file = data[1];
    if (data.size() > 2 && !data[2].empty() && !hex_u64(data[2], b.last_cluster)) return Blocker{};
    if (data.size() > 3 && !data[3].empty() && !hex_u64(data[3], b.target)) return Blocker{};
    if (data.size() > 4) b.flags = data[4];
    b.ok = !b.file.empty();
    return b;
}

enum class BlockKind { NONE, PAGEFILE, HIBERFIL, SHADOW, USN, MFT, LOG, OTHER };
inline bool has_ci(const std::wstring& s, const wchar_t* n) {
    std::wstring a = s, b = n; for (auto& c : a) c = (wchar_t)towlower(c); for (auto& c : b) c = (wchar_t)towlower(c);
    return a.find(b) != std::wstring::npos;
}
inline BlockKind classify_blocker(const std::wstring& f) {
    if (f.empty()) return BlockKind::NONE;
    if (has_ci(f, L"pagefile.sys") || has_ci(f, L"swapfile.sys")) return BlockKind::PAGEFILE;
    if (has_ci(f, L"hiberfil.sys")) return BlockKind::HIBERFIL;
    if (has_ci(f, L"System Volume Information")) return BlockKind::SHADOW;
    if (has_ci(f, L"$UsnJrnl")) return BlockKind::USN;
    if (has_ci(f, L"$LogFile")) return BlockKind::LOG;
    if (has_ci(f, L"$Mft") || has_ci(f, L"$BitMap") || has_ci(f, L"$Secure") || has_ci(f, L"$Extend")) return BlockKind::MFT;
    return BlockKind::OTHER;
}
inline const wchar_t* blocker_name(BlockKind k) {
    switch (k) {
        case BlockKind::PAGEFILE: return L"arquivo de paginação (pagefile.sys)";
        case BlockKind::HIBERFIL: return L"arquivo de hibernação (hiberfil.sys)";
        case BlockKind::SHADOW: return L"pontos de restauração (System Volume Information)";
        case BlockKind::USN: return L"diário de alterações do NTFS ($UsnJrnl)";
        case BlockKind::LOG: return L"registro de transações do NTFS ($LogFile)";
        case BlockKind::MFT: return L"tabela de arquivos do NTFS ($MFT)";
        case BlockKind::OTHER: return L"arquivo do sistema que não pode ser movido";
        default: return L"não identificado";
    }
}
// O que o Setup pode fazer, sem programas de terceiros, para liberar a reducao.
inline const wchar_t* blocker_fix(BlockKind k) {
    switch (k) {
        case BlockKind::HIBERFIL: return L"desligar a hibernação (powercfg /h off) — sem reiniciar";
        case BlockKind::USN: return L"recriar o diário do NTFS (fsutil usn deletejournal) — sem reiniciar";
        case BlockKind::SHADOW: return L"apagar os pontos de restauração de C: (vssadmin) — sem reiniciar";
        case BlockKind::PAGEFILE: return L"desligar a paginação de C: por um boot e reiniciar; o Setup reabre sozinho e religa ao terminar";
        default: return L"";
    }
}

// Sem o evento 259 nao ha como saber qual arquivo trava a reducao de C:. Se o limite do Windows ja foi lido
// e esta abaixo do recomendado, o Setup oferece tentar as causas comuns uma a uma (acoes.hpp: sweep_unknown_blocker).
inline bool offers_sweep(bool blocker_known, bool shrink_known, uint64_t cap_mb, uint64_t rec_mb) {
    return !blocker_known && shrink_known && cap_mb < rec_mb;
}

// ---------------------------------------------------------------- relatorio de bateria (powercfg /batteryreport /xml)
struct Battery { bool ok = false; uint64_t design = 0, full = 0; long cycles = -1; std::wstring maker, name, chem, serial; };
inline std::wstring xml_tag(const std::wstring& x, const wchar_t* tag, size_t from = 0) {
    const std::wstring o = std::wstring(L"<") + tag + L">", c = std::wstring(L"</") + tag + L">";
    size_t a = x.find(o, from); if (a == std::wstring::npos) return L"";
    size_t z = x.find(c, a); if (z == std::wstring::npos) return L"";
    std::wstring v = xml_unescape(x.substr(a + o.size(), z - a - o.size()));
    while (!v.empty() && iswspace(v.back())) v.pop_back();
    size_t s = 0; while (s < v.size() && iswspace(v[s])) ++s;
    return v.substr(s);
}
inline Battery parse_battery_xml(const std::wstring& x) {
    Battery b;
    const size_t bs = x.find(L"<Batteries");
    const size_t at = x.find(L"<Battery>", bs == std::wstring::npos ? 0 : bs);
    if (at == std::wstring::npos) return b;
    b.maker = xml_tag(x, L"Manufacturer", at); b.name = xml_tag(x, L"Id", at); b.chem = xml_tag(x, L"Chemistry", at); b.serial = xml_tag(x, L"SerialNumber", at);
    const std::wstring d = xml_tag(x, L"DesignCapacity", at), f = xml_tag(x, L"FullChargeCapacity", at), c = xml_tag(x, L"CycleCount", at);
    b.design = wcstoull(d.c_str(), nullptr, 10); b.full = wcstoull(f.c_str(), nullptr, 10);
    if (!c.empty()) b.cycles = wcstol(c.c_str(), nullptr, 10);
    b.ok = b.design > 0;
    return b;
}

// ---------------------------------------------------------------- pre-verificacao de seguranca (P1-1..P1-4)
// Politica pura (sem API Win32): validada no --autoteste e na suite de host ASan+UBSan.
struct PreflightInput {
    bool simulation     = false;
    bool require_gpt    = true;
    // Estado do disco e desconhecido ate o chamador validar o alvo real.
    // Falhar fechado evita aprovar preflight com entrada parcialmente inicializada.
    bool disk_ok        = false;
    bool disk_gpt       = false;
    bool bl_known       = false;
    bool bitlocker      = false;
    bool sb_known       = false;
    bool secure_boot    = false;
    bool esp_inspected  = false;
    uint64_t esp_free   = 0;
    uint64_t efi_bytes  = 0;
    uint64_t esp_margin = 2ull * 1024ull * 1024ull; // 2 MiB de folga na ESP
};

inline bool check_install_preflight(const PreflightInput& in, std::wstring& err) {
    err.clear();
    if (in.simulation) return true;
    if (!in.disk_ok) {
        err = L"Disco de destino nao foi identificado com seguranca: operacao abortada antes de alterar o disco.";
        return false;
    }
    if (in.require_gpt && !in.disk_gpt) {
        err = L"Disco do Windows nao identificado como GPT: operacao abortada antes de alterar o disco.";
        return false;
    }
    if (!in.bl_known) {
        err = L"Estado do BitLocker desconhecido: impossivel confirmar que C: esta protegido de forma segura; operacao abortada.";
        return false;
    }
    if (in.bitlocker) {
        err = L"BitLocker ativo em C:: suspenda (manage-bde -protectors -disable C:) ou desligue antes de particionar/instalar.";
        return false;
    }
    if (!in.sb_known) {
        err = L"Estado do Secure Boot desconhecido: impossivel confirmar o estado UEFI; operacao abortada.";
        return false;
    }
    if (in.secure_boot) {
        err = L"Secure Boot ativado no firmware UEFI: entre na BIOS (Dell: F2 -> Secure Boot -> Disabled) antes de instalar o GiraOS.";
        return false;
    }
    if (in.efi_bytes > 0 && !in.esp_inspected) {
        err = L"Nao foi possivel inspecionar o espaco livre da particao EFI (ESP): operacao abortada antes de gravar o carregador.";
        return false;
    }
    if (in.esp_inspected && in.efi_bytes > 0) {
        if (in.efi_bytes > (~uint64_t{0}) - in.esp_margin) {
            err = L"Overflow na soma do tamanho EFI e da margem de seguranca da ESP: operacao abortada.";
            return false;
        }
        const uint64_t needed = in.efi_bytes + in.esp_margin;
        if (in.esp_free < needed) {
            err = L"Espaco livre insuficiente na particao EFI (ESP) para gravar BOOTX64.EFI com folga de seguranca.";
            return false;
        }
    }
    return true;
}

} // namespace gs