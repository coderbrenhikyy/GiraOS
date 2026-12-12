// GiraOS Elite v4.5.0 — Suite de host (ASan + UBSan) para o instalador Windows (tools/windows_setup/analise.hpp)
#include <cstdio>
#include <cstdint>
#include <string>
#include "../tools/windows_setup/analise.hpp"

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char* msg) {
    if (ok) { ++g_pass; }
    else { ++g_fail; std::printf("[FAIL] %s\n", msg); }
}

int main() {
    using namespace gs;

    // 1. parse_querymax em pt-BR, en-US, es-ES, de-DE e formato com parenteses
    check(parse_querymax(L"O n\u00famero m\u00e1ximo de bytes recuper\u00e1veis \u00e9: 1538 MB") == 1538ull * 1048576ull,
          "win_setup: parse_querymax pt-BR MB");
    check(parse_querymax(L"The maximum number of reclaimable bytes is:  45 GB (46080 MB)") == 46080ull * 1048576ull,
          "win_setup: parse_querymax en-US com parenteses");
    check(parse_querymax(L"Die maximale Anzahl wiederherstellbarer Bytes ist: 12,5 GB") == static_cast<uint64_t>(12.5 * 1073741824.0 + 0.5),
          "win_setup: parse_querymax de-DE decimal com virgula");
    check(parse_querymax(L"saida sem numeros") == 0ull,
          "win_setup: parse_querymax vazio devolve 0");
    uint64_t parsed_bytes = 0;
    check(parse_size_at(L"12,5 GB", 0, parsed_bytes) && parsed_bytes == static_cast<uint64_t>(12.5 * 1073741824.0 + 0.5),
          "win_setup: parse_size_at usa aritmetica inteira para decimal GB");
    check(!parse_size_at(std::wstring(100, L'9') + L" TB", 0, parsed_bytes),
          "win_setup: parse_size_at rejeita valor decimal fora de uint64 sem converter double");
    check(parse_querymax(L"O limite e: 18446744073709551615 TB") == 0ull,
          "win_setup: querymax numerico excessivo e rejeitado, sem wraparound");
    check(hex_u64(L"FFFFFFFFFFFFFFFF", parsed_bytes) && parsed_bytes == UINT64_MAX,
          "win_setup: hex_u64 aceita uint64 maximo");
    check(!hex_u64(L"10000000000000000", parsed_bytes),
          "win_setup: hex_u64 rejeita overflow hexadecimal");

    // 2. parse_defrag259 + classify_blocker
    const std::wstring xml259 =
        L"<Event><EventData>"
        L"<Data Name='Volume'>\\\\?\\Volume{1234}\\</Data>"
        L"<Data Name='File'>\\pagefile.sys</Data>"
        L"<Data Name='LastCluster'>0x1A2B3C</Data>"
        L"<Data Name='Target'>0x1000</Data>"
        L"<Data Name='Flags'>unmovable</Data>"
        L"</EventData></Event>";
    Blocker b = parse_defrag259(xml259);
    check(b.ok && b.file == L"\\pagefile.sys" && b.last_cluster == 0x1A2B3Cull,
          "win_setup: parse_defrag259 extrai arquivo e cluster hex");
    const std::wstring xml259_bad_hex =
        L"<Event><EventData><Data>vol</Data><Data>file</Data>"
        L"<Data>0x10000000000000000</Data></EventData></Event>";
    check(!parse_defrag259(xml259_bad_hex).ok,
          "win_setup: evento 259 rejeita cluster hexadecimal fora de uint64");
    const std::wstring xml259_tag_prefix =
        L"<Event><EventData><Database>noise</Database><Data>vol</Data>"
        L"<Data>\\pagefile.sys</Data></EventData></Event>";
    check(parse_defrag259(xml259_tag_prefix).file == L"\\pagefile.sys",
          "win_setup: parser XML nao confunde Data com Database");
    check(classify_blocker(b.file) == BlockKind::PAGEFILE,
          "win_setup: classify_blocker identifica pagefile.sys");
    check(classify_blocker(L"\\hiberfil.sys") == BlockKind::HIBERFIL,
          "win_setup: classify_blocker identifica hiberfil.sys");
    check(classify_blocker(L"\\System Volume Information\\{guid}") == BlockKind::SHADOW,
          "win_setup: classify_blocker identifica pontos de restauracao");
    check(classify_blocker(L"\\$Extend\\$UsnJrnl:$J") == BlockKind::USN,
          "win_setup: classify_blocker identifica $UsnJrnl");

    // 3. parse_battery_xml
    const std::wstring bat_xml =
        L"<BatteryReport><Batteries><Battery>"
        L"<Id>DELL M5Y1K55</Id><Manufacturer>SMP</Manufacturer><Chemistry>LION</Chemistry>"
        L"<SerialNumber>1234</SerialNumber><DesignCapacity>41440</DesignCapacity>"
        L"<FullChargeCapacity>33152</FullChargeCapacity><CycleCount>42</CycleCount>"
        L"</Battery></Batteries></BatteryReport>";
    Battery bat = parse_battery_xml(bat_xml);
    check(bat.ok && bat.design == 41440ull && bat.full == 33152ull && bat.cycles == 42,
          "win_setup: parse_battery_xml extrai capacidades e ciclos");

    // 4. check_install_preflight (P1 BitLocker, Secure Boot, GPT, ESP free space, simulacao)
    std::wstring err;
    PreflightInput defaults_in{};
    check(!check_install_preflight(defaults_in, err) && has_ci(err, L"Disco"),
          "win_setup P1: disco nao identificado por padrao e recusado (fail-closed)");
    PreflightInput ok_in{};
    ok_in.disk_ok = true; ok_in.disk_gpt = true;
    ok_in.bl_known = true; ok_in.bitlocker = false;
    ok_in.sb_known = true; ok_in.secure_boot = false;
    ok_in.esp_inspected = true; ok_in.esp_free = 32ull * 1048576ull; ok_in.efi_bytes = 5ull * 1048576ull;
    check(check_install_preflight(ok_in, err) && err.empty(),
          "win_setup P1: preflight limpo (GPT, sem BitLocker, sem Secure Boot, ESP 32 MiB) aprova");

    PreflightInput missing_disk_in = ok_in; missing_disk_in.disk_ok = false;
    check(!check_install_preflight(missing_disk_in, err) && has_ci(err, L"Disco"),
          "win_setup P1: destino nao identificado bloqueia fail-closed");

    PreflightInput unknown_bl_in = ok_in; unknown_bl_in.bl_known = false;
    check(!check_install_preflight(unknown_bl_in, err) && has_ci(err, L"BitLocker"),
          "win_setup P1: estado do BitLocker desconhecido bloqueia fail-closed");

    PreflightInput unknown_sb_in = ok_in; unknown_sb_in.sb_known = false;
    check(!check_install_preflight(unknown_sb_in, err) && has_ci(err, L"Secure Boot"),
          "win_setup P1: estado do Secure Boot desconhecido bloqueia fail-closed");

    PreflightInput unknown_esp_in = ok_in; unknown_esp_in.esp_inspected = false;
    check(!check_install_preflight(unknown_esp_in, err) && has_ci(err, L"ESP"),
          "win_setup P1: espaco livre ESP desconhecido bloqueia fail-closed");

    PreflightInput bl_in = ok_in; bl_in.bitlocker = true;
    check(!check_install_preflight(bl_in, err) && has_ci(err, L"BitLocker"),
          "win_setup P1: BitLocker ativo bloqueia instalacao fail-closed");

    PreflightInput sb_in = ok_in; sb_in.secure_boot = true;
    check(!check_install_preflight(sb_in, err) && has_ci(err, L"Secure Boot"),
          "win_setup P1: Secure Boot ativo bloqueia instalacao fail-closed");

    PreflightInput mbr_in = ok_in; mbr_in.disk_gpt = false;
    check(!check_install_preflight(mbr_in, err) && has_ci(err, L"GPT"),
          "win_setup P1: disco MBR (nao-GPT) bloqueia dual boot fail-closed");

    PreflightInput esp_in = ok_in; esp_in.esp_free = 4ull * 1048576ull; // < 5 MiB + 2 MiB margem
    check(!check_install_preflight(esp_in, err) && has_ci(err, L"ESP"),
          "win_setup P1: ESP sem folga de 2 MiB bloqueia antes de reduzir C:");

    PreflightInput overflow_in = ok_in; overflow_in.efi_bytes = 4096; overflow_in.esp_margin = ~uint64_t{0};
    check(!check_install_preflight(overflow_in, err) && has_ci(err, L"Overflow"),
          "win_setup P1: overflow da margem da ESP bloqueia fail-closed");

    PreflightInput sim_in = bl_in; sim_in.secure_boot = true; sim_in.simulation = true;
    check(check_install_preflight(sim_in, err),
          "win_setup P1: modo simulacao permite inspecao sem alterar o disco");

    // Captura do usuario: querymax = 141 MB, evento 259 ausente -> o Setup precisa oferecer "Liberar espaco".
    check(parse_querymax(L"O número máximo de bytes recuperáveis é: 141 MB") == 141ull * 1048576ull,
          "win_setup: parse_querymax 141 MB (caso real do usuario)");
    check(offers_sweep(false, true, 13, 4096), "win_setup: sem evento 259 e limite baixo oferece a varredura");
    check(!offers_sweep(true, true, 13, 4096), "win_setup: arquivo identificado usa a correcao especifica, nao a varredura");
    check(!offers_sweep(false, false, 0, 4096) && !offers_sweep(false, true, 4096, 4096),
          "win_setup: sem limite lido ou com espaco suficiente nao oferece a varredura");

    std::printf("[GiraOS Windows Setup Host Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}