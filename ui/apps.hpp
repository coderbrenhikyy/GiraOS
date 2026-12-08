#pragma once
#include "../kernel/console.hpp"
#include "../kernel/forge.hpp"
#include "../kernel/fat.hpp"
#include "../kernel/archive.hpp"
#include "../kernel/audio/player.hpp"

// Acoes de alto nivel compartilhadas pelo GiraShell, pelo Explorador e pelo
// GiraStudio: executar (GiraForge/GiraCompat), inspecionar, extrair, montar
// imagens FAT e analisar/compilar projetos. Toda saida vai para um Console.
namespace apps {

inline void print_block(Console& con, const char* s, size_t n, Tone t = Tone::NORMAL) {
    // escreve em pedacos de linha (o console quebra por largura)
    kbuf line;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        if (c == '\n') { con.line(line.c_str(), t); line.clear(); continue; }
        if (c == '\r') continue;
        if (static_cast<uint8_t>(c) < 0x20 && c != '\t') c = '?';
        line.push(c);
        if (line.size > 180) { con.line(line.c_str(), t); line.clear(); }
    }
    if (line.size) con.line(line.c_str(), t);
    line.release();
}

inline const uint8_t* bytes(const OmniNode& n) { return reinterpret_cast<const uint8_t*>(n.content); }

inline archive::TypeInfo type_of(OmniFS& fs, int node) {
    const OmniNode& n = fs.node(node);
    return archive::detect(n.name, bytes(n), n.size_bytes);
}

inline void report_run(Console& con, const char* name, const char* engine, bool ok, int64_t exit_code, uint64_t instr, const kbuf& out, const kbuf* err, const char* err_c = nullptr) {
    char h[160] = "[executar] ";
    kstd::strcat_safe(h, name, sizeof(h));
    kstd::strcat_safe(h, " — ", sizeof(h));
    kstd::strcat_safe(h, engine, sizeof(h));
    con.line(h, Tone::ACCENT);
    if (out.size) print_block(con, out.c_str(), out.size);
    if (err && err->size) print_block(con, err->c_str(), err->size, Tone::ERR);
    if (err_c && err_c[0]) con.line(err_c, Tone::ERR);
    char f[96] = "";
    kstd::strcat_safe(f, ok ? "[ok] " : "[falha] ", sizeof(f));
    kstd::strcat_safe(f, "codigo de saida ", sizeof(f));
    char num[24];
    kstd::i64_to_str(exit_code, num);
    kstd::strcat_safe(f, num, sizeof(f));
    kstd::strcat_safe(f, " · ", sizeof(f));
    kstd::cat_u64(f, instr, sizeof(f));
    kstd::strcat_safe(f, " instrucoes/ops", sizeof(f));
    con.line(f, ok ? Tone::OK : Tone::ERR);
}

inline void print_project(Console& con, OmniFS& fs, const forge::Project& p) {
    char l[192];
    kstd::strcpy_safe(l, "Projeto: ", sizeof(l)); kstd::strcat_safe(l, p.name, sizeof(l));
    if (p.version[0]) { kstd::strcat_safe(l, " v", sizeof(l)); kstd::strcat_safe(l, p.version, sizeof(l)); }
    kstd::strcat_safe(l, " · ", sizeof(l)); kstd::strcat_safe(l, forge::kind_name(p.kind), sizeof(l));
    con.line(l, Tone::ACCENT);
    kstd::strcpy_safe(l, "Manifesto: ", sizeof(l)); kstd::strcat_safe(l, p.manifest, sizeof(l));
    kstd::strcat_safe(l, " · entrada: ", sizeof(l)); kstd::strcat_safe(l, p.entry, sizeof(l));
    con.line(l);
    kstd::strcpy_safe(l, "Fontes (", sizeof(l)); kstd::cat_u64(l, p.sources.size, sizeof(l)); kstd::strcat_safe(l, "):", sizeof(l));
    for (size_t i = 0; i < p.sources.size && i < 12; ++i) { kstd::strcat_safe(l, " ", sizeof(l)); kstd::strcat_safe(l, fs.node(p.sources[i]).name, sizeof(l)); }
    con.line(l);
    for (size_t i = 0; i < p.deps.size; ++i) {
        kstd::strcpy_safe(l, p.deps[i].internal ? "  dep interna  " : "  dep externa  ", sizeof(l));
        kstd::strcat_safe(l, p.deps[i].name, sizeof(l));
        kstd::strcat_safe(l, " ", sizeof(l));
        kstd::strcat_safe(l, p.deps[i].spec, sizeof(l));
        if (!p.deps[i].internal) kstd::strcat_safe(l, "  (nao vendorizada: so codigo do repositorio e executado)", sizeof(l));
        con.line(l, p.deps[i].internal ? Tone::OK : Tone::DIM);
    }
}

// executa qualquer coisa executavel: projeto (pasta), script, .gapp ou binario estrangeiro
inline bool run_node(OmniFS& fs, int node, Console& con) {
    const OmniNode& n = fs.node(node);
    if (n.is_dir) {
        forge::Project p;
        forge::Analyzer an(fs);
        if (!an.analyze(node, p)) { con.line("GiraForge: projeto nao reconhecido", Tone::ERR); print_block(con, p.log.c_str(), p.log.size, Tone::DIM); p.release(); return false; }
        print_project(con, fs, p);
        forge::RunResult R = forge::run_project(fs, p);
        report_run(con, p.name, R.engine, R.ok, R.exit_code, R.instructions, R.out, &R.err);
        bool ok = R.ok;
        R.release();
        p.release();
        return ok;
    }
    archive::TypeInfo t = type_of(fs, node);
    using K = archive::Kind;
    if (t.kind == K::SRC_PY || t.kind == K::SRC_JS || t.kind == K::SRC_SHELL) {
        forge::RunResult R = t.kind == K::SRC_SHELL ? forge::run_shell_node(fs, node) : forge::run_script_node(fs, node, t.kind == K::SRC_PY ? forge::Lang::PYTHON : forge::Lang::JS);
        report_run(con, n.name, R.engine, R.ok, R.exit_code, R.instructions, R.out, &R.err);
        bool ok = R.ok; R.release(); return ok;
    }
    if (t.kind == K::SRC_C || t.kind == K::SRC_CPP) {
        forge::Project p;
        p.kind = forge::Kind::C;
        p.dir = n.parent_idx;
        kstd::strcpy_safe(p.name, n.name, sizeof(p.name));
        p.sources.push(node);
        forge::RunResult R = forge::run_project(fs, p);
        report_run(con, n.name, R.engine, R.ok, R.exit_code, R.instructions, R.out, &R.err);
        bool ok = R.ok; R.release(); p.release(); return ok;
    }
    if (t.kind == K::GAPP) {
        forge::RunResult R = forge::run_gapp(fs, bytes(n), n.size_bytes);
        report_run(con, n.name, R.engine, R.ok, R.exit_code, R.instructions, R.out, &R.err);
        bool ok = R.ok; R.release(); return ok;
    }
    if (t.kind == K::ELF || t.kind == K::PE || t.kind == K::MACHO || t.kind == K::DEX || t.kind == K::APK) {
        compat::Result X = compat::run_bytes(n.name, bytes(n), n.size_bytes, fs, n.parent_idx);
        char eng[96] = "GiraCompat: ";
        kstd::strcat_safe(eng, X.kind, sizeof(eng));
        if (X.arch[0]) { kstd::strcat_safe(eng, " ", sizeof(eng)); kstd::strcat_safe(eng, X.arch, sizeof(eng)); }
        report_run(con, n.name, eng, X.ok, X.exit_code, X.instructions, X.output, nullptr, X.error);
        if (X.events.size) print_block(con, X.events.c_str(), X.events.size, Tone::DIM);
        bool ok = X.ok; X.release(); return ok;
    }
    char m[128] = "nao executavel: ";
    kstd::strcat_safe(m, n.name, sizeof(m));
    kstd::strcat_safe(m, " (", sizeof(m));
    kstd::strcat_safe(m, t.label, sizeof(m));
    kstd::strcat_safe(m, ")", sizeof(m));
    con.line(m, Tone::ERR);
    return false;
}

template <typename T> inline audio::Decoder* make_dec() { void* m = kmalloc(sizeof(T)); return m ? new (m) T() : nullptr; }

inline void inspect_node(OmniFS& fs, int node, Console& con) {
    const OmniNode& n = fs.node(node);
    archive::TypeInfo t = type_of(fs, node);
    char h[160];
    kstd::strcpy_safe(h, n.name, sizeof(h));
    kstd::strcat_safe(h, ": ", sizeof(h));
    kstd::strcat_safe(h, t.label, sizeof(h));
    kstd::strcat_safe(h, " [", sizeof(h));
    kstd::strcat_safe(h, t.category, sizeof(h));
    kstd::strcat_safe(h, "] · ", sizeof(h));
    kstd::cat_u64(h, n.size_bytes, sizeof(h));
    kstd::strcat_safe(h, " B", sizeof(h));
    con.line(h, Tone::ACCENT);
    using K = archive::Kind;
    if (t.kind == K::ZIP || t.kind == K::TAR || t.kind == K::GZIP || t.kind == K::TARGZ || t.kind == K::RAR || t.kind == K::APK) {
        archive::Listing L;
        kbuf scratch;
        const uint8_t* base = nullptr;
        size_t blen = 0;
        if (!archive::list_any(n.name, bytes(n), n.size_bytes, L, scratch, base, blen)) {
            con.line(L.error ? L.error : "falha ao listar", Tone::ERR);
        } else {
            for (size_t i = 0; i < L.entries.size && i < 200; ++i) {
                const archive::Entry& e = L.entries[i];
                char l[300];
                kstd::strcpy_safe(l, e.is_dir ? "  [dir] " : "        ", sizeof(l));
                kstd::strcat_safe(l, e.name, sizeof(l));
                if (!e.is_dir) { kstd::strcat_safe(l, "  ", sizeof(l)); kstd::cat_u64(l, e.size, sizeof(l)); kstd::strcat_safe(l, " B", sizeof(l)); }
                if (!e.supported) kstd::strcat_safe(l, "  (metodo nao suportado)", sizeof(l));
                con.line(l, e.supported ? Tone::NORMAL : Tone::WARN);
            }
            char l[64] = "";
            kstd::cat_u64(l, L.entries.size, sizeof(l));
            kstd::strcat_safe(l, " entrada(s)", sizeof(l));
            con.line(l, Tone::DIM);
        }
        L.release();
        scratch.release();
        if (t.kind != K::APK) return;
    }
    if (t.kind == K::ELF || t.kind == K::PE || t.kind == K::MACHO || t.kind == K::DEX || t.kind == K::APK || t.kind == K::GAPP) {
        kbuf o;
        compat::inspect(n.name, bytes(n), n.size_bytes, o);
        print_block(con, o.c_str(), o.size);
        o.release();
        return;
    }
    if (t.kind == K::WAV || t.kind == K::MP3 || t.kind == K::FLAC || t.kind == K::OGG) {
        audio::Decoder* d = t.kind == K::WAV ? make_dec<audio::WavDecoder>() : t.kind == K::FLAC ? make_dec<audio::FlacDecoder>() : t.kind == K::MP3 ? make_dec<audio::Mp3Decoder>() : make_dec<audio::VorbisDecoder>();
        if (!d) { con.line("sem memoria", Tone::ERR); return; }
        if (!d->open(bytes(n), n.size_bytes)) { con.line(d->error(), Tone::ERR); d->release(); kfree(d); return; }
        char l[256];
        kstd::strcpy_safe(l, "  ", sizeof(l));
        kstd::cat_u64(l, d->rate(), sizeof(l)); kstd::strcat_safe(l, " Hz · ", sizeof(l));
        kstd::cat_u64(l, d->source_channels(), sizeof(l)); kstd::strcat_safe(l, " canal(is) · ", sizeof(l));
        uint64_t secs = d->rate() ? d->total_frames() / d->rate() : 0;
        kstd::cat_u64(l, secs / 60, sizeof(l)); kstd::strcat_safe(l, ":", sizeof(l)); kstd::cat_u64_pad(l, secs % 60, 2, sizeof(l));
        con.line(l);
        const audio::Meta& m = d->meta();
        if (m.title[0]) { kstd::strcpy_safe(l, "  titulo: ", sizeof(l)); kstd::strcat_safe(l, m.title, sizeof(l)); con.line(l); }
        if (m.artist[0]) { kstd::strcpy_safe(l, "  artista: ", sizeof(l)); kstd::strcat_safe(l, m.artist, sizeof(l)); con.line(l); }
        if (m.album[0]) { kstd::strcpy_safe(l, "  album: ", sizeof(l)); kstd::strcat_safe(l, m.album, sizeof(l)); con.line(l); }
        kstd::strcpy_safe(l, "  codec: ", sizeof(l)); kstd::strcat_safe(l, d->codec_name(), sizeof(l));
        if (d->bitrate_kbps()) { kstd::strcat_safe(l, " · ", sizeof(l)); kstd::cat_u64(l, d->bitrate_kbps(), sizeof(l)); kstd::strcat_safe(l, " kbps", sizeof(l)); }
        con.line(l);
        d->release();
        kfree(d);
        return;
    }
    if (t.kind == K::DISK_IMAGE) { con.line("  imagem de disco FAT: use 'montar' para navegar", Tone::DIM); return; }
}

inline int ensure_dir(OmniFS& fs, const char* path) { return fs.mkdirs(0, path); }

inline bool extract_node(OmniFS& fs, int node, int dest, Console& con) {
    const OmniNode& n = fs.node(node);
    if (dest < 0) {
        // padrao: pasta com o nome do arquivo (sem extensao) ao lado dele
        char nm[64];
        kstd::strcpy_safe(nm, n.name, sizeof(nm));
        for (int i = static_cast<int>(kstd::strlen(nm)) - 1; i > 0; --i) if (nm[i] == '.') { nm[i] = 0; if (i > 4 && kstd::streq(nm + i - 4, ".tar")) nm[i - 4] = 0; break; }
        kstd::strcat_safe(nm, "_extraido", sizeof(nm));
        dest = fs.find_child(n.parent_idx, nm);
        if (dest < 0) dest = fs.create(n.parent_idx, nm, true);
        if (dest < 0) { con.line("nao foi possivel criar a pasta de destino", Tone::ERR); return false; }
    }
    archive::ExtractResult R = archive::extract_all(fs, dest, n.name, bytes(n), n.size_bytes);
    char p[128];
    fs.build_path(dest, p, sizeof(p));
    char l[256] = "[extrair] ";
    kstd::strcat_safe(l, n.name, sizeof(l)); kstd::strcat_safe(l, " -> ", sizeof(l)); kstd::strcat_safe(l, p, sizeof(l));
    kstd::strcat_safe(l, ": ", sizeof(l));
    kstd::cat_u64(l, R.files, sizeof(l)); kstd::strcat_safe(l, " arquivo(s), ", sizeof(l));
    kstd::cat_u64(l, R.dirs, sizeof(l)); kstd::strcat_safe(l, " pasta(s), ", sizeof(l));
    kstd::cat_u64(l, R.bytes, sizeof(l)); kstd::strcat_safe(l, " B", sizeof(l));
    if (R.failed) { kstd::strcat_safe(l, ", falhas: ", sizeof(l)); kstd::cat_u64(l, R.failed, sizeof(l)); }
    con.line(l, R.failed ? Tone::WARN : Tone::OK);
    if (R.last_error) con.line(R.last_error, Tone::WARN);
    return R.files + R.dirs > 0;
}

inline bool mount_node(OmniFS& fs, int node, Console& con, int* out_dir = nullptr) {
    const OmniNode& n = fs.node(node);
    int base = ensure_dir(fs, "/montado");
    char nm[64];
    kstd::strcpy_safe(nm, n.name, sizeof(nm));
    for (char* c = nm; *c; ++c) if (*c == '.') *c = '_';
    int old = fs.find_child(base, nm);
    if (old >= 0) fs.remove_tree(old);
    int dest = fs.create(base, nm, true);
    fat::MountResult R = fat::mount_image(fs, bytes(n), n.size_bytes, dest);
    if (!R.ok) { con.line(R.error ? R.error : "falha ao montar", Tone::ERR); fs.remove_tree(dest); return false; }
    char l[200] = "[montar] FAT";
    kstd::cat_u64(l, R.fat_bits, sizeof(l));
    kstd::strcat_safe(l, " '", sizeof(l)); kstd::strcat_safe(l, R.label, sizeof(l)); kstd::strcat_safe(l, "' em /montado/", sizeof(l)); kstd::strcat_safe(l, nm, sizeof(l));
    kstd::strcat_safe(l, ": ", sizeof(l)); kstd::cat_u64(l, R.files, sizeof(l)); kstd::strcat_safe(l, " arquivos, ", sizeof(l));
    kstd::cat_u64(l, R.dirs, sizeof(l)); kstd::strcat_safe(l, " pastas", sizeof(l));
    con.line(l, Tone::OK);
    if (out_dir) *out_dir = dest;
    return true;
}

inline bool build_dir(OmniFS& fs, int dir, Console& con, int* app_node = nullptr) {
    forge::Project p;
    forge::Analyzer an(fs);
    if (!an.analyze(dir, p)) { con.line("GiraForge: projeto nao reconhecido", Tone::ERR); print_block(con, p.log.c_str(), p.log.size, Tone::DIM); p.release(); return false; }
    print_project(con, fs, p);
    int apps_dir = ensure_dir(fs, "/apps");
    forge::BuildResult B = forge::build_app(fs, p, apps_dir);
    if (!B.ok) { con.line(B.error, Tone::ERR); B.release(); p.release(); return false; }
    print_block(con, B.log.c_str(), B.log.size, Tone::DIM);
    char l[200] = "[gira build] app instalado: ";
    kstd::strcat_safe(l, B.app_path, sizeof(l));
    con.line(l, Tone::OK);
    if (app_node) *app_node = B.app_node;
    B.release();
    p.release();
    return true;
}
} // namespace apps

